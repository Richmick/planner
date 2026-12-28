import json
import os
import queue
import re
import shutil
import subprocess
import threading
import time
from contextlib import ExitStack, contextmanager
from datetime import date, timedelta
from http.client import HTTPConnection
from http.cookies import SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import parse_qs, urlsplit

from database import HOST, ROOT, create_users_db, free_port
from firebase import OPENSSL, configure_firebase


SERVICES = ("users", "frontend", "scheduler", "notifier", "calendars", "gateway")


def executable(binaries, name):
	return binaries / ("planner-" + name + (".exe" if os.name == "nt" else ""))


def check_binaries(binaries):
	missing = [name for name in SERVICES if not executable(binaries, name).is_file()]
	if missing:
		raise FileNotFoundError(f"Missing services in {binaries}: {', '.join(missing)}. "
			"Build the build-all target and run CTest with the same configuration.")


class Client:
	def __init__(self, port):
		self.port = port
		self.cookies = SimpleCookie()

	def request(self, method, path, status=200, data=None, headers=None):
		headers = dict(headers or {})
		if self.cookies:
			headers["Cookie"] = "; ".join(f"{key}={item.coded_value}" for key, item in self.cookies.items())
		if data is not None:
			headers["Content-Type"] = "application/json"
			data = json.dumps(data)
		conn = HTTPConnection(HOST, self.port, timeout=10)
		try:
			conn.request(method, path, data, headers)
			response = conn.getresponse()
			body = response.read()
			for name, value in response.getheaders():
				if name.lower() == "set-cookie":
					self.cookies.load(value)
			if response.status != status:
				raise AssertionError(f"{method} {path}: expected {status}, got {response.status} {body[:500]!r}")
			if body and "application/json" in response.getheader("Content-Type", ""):
				return json.loads(body)
			return body
		finally:
			conn.close()


class NotifierProxy(BaseHTTPRequestHandler):
	def do_GET(self):
		url = urlsplit(self.path)
		params = parse_qs(url.query)
		if url.path == "/api/v1/ruz/search/groups":
			groups = [{"name": "Test/101", "id": 101}] if params.get("q") == ["Test/101"] else []
			body = {"groups": groups}
		elif url.path == "/api/v1/ruz/scheduler/101":
			start = date.fromisoformat(params["date"][0])
			body = {"days": [
				{"date": (start + timedelta(days=offset)).isoformat(), "lessons": [
					{"id": 42, "subject": name, "time_start": "09:00", "time_end": "10:30"}
				]} for offset, name in enumerate(("Lecture", "Outside range"))
			]}
		else:
			self.send_error(404)
			return
		data = json.dumps(body).encode()
		self.send_response(200)
		self.send_header("Content-Type", "application/json")
		self.send_header("Content-Length", str(len(data)))
		self.end_headers()
		self.wfile.write(data)

	def do_POST(self):
		body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
		headers = {"recipient-id": self.headers["recipient-id"]}
		if self.path == "/api/notify":
			key = self.headers["idempotency-key"]
			headers["idempotency-key"] = key
			# Lose the acknowledgement after storage to exercise duplicate delivery.
			self.server.client.request("POST", self.path, 202, body, headers)
			self.server.deliveries.put({"id": key, "payload": body})
			status = self.server.delivery_status
			self.server.delivery_status = 202
		else:
			self.server.requests.append((self.path, body))
			status = self.server.status
			if status == 202:
				self.server.client.request("POST", self.path, 202, body, headers)
		self.send_response(status)
		self.send_header("Content-Length", "0")
		self.end_headers()

	def log_message(self, *args):
		pass


def config(name):
	raw = (ROOT / f"config/{name}.json").read_text(encoding="utf-8-sig")
	cfg = json.loads(re.sub(r"(?m)^[ \t]*//.*|[ \t]+//.*", "", raw))
	cfg["listeners"] = [{"address": HOST, "port": free_port()}]
	cfg["app"]["upload_path"] = f"./{name}-uploads"
	cfg["plugins"] = [p for p in cfg["plugins"] if p["name"] != "drogon::plugin::AccessLogger"]
	return cfg


@contextmanager
def service(binaries, work, name, cfg, probe, status=200, env=None):
	port = cfg["listeners"][0]["port"]
	binary = executable(binaries, name)
	filename = f"{name}.json"
	(work / filename).write_text(json.dumps(cfg), encoding="utf-8")
	log = work / f"{name}.log"
	with log.open("wb") as output:
		process = subprocess.Popen([binary, filename], cwd=work, stdout=output, stderr=output, env=env)
	try:
		deadline = time.monotonic() + 10
		while process.poll() is None and time.monotonic() < deadline:
			try:
				Client(port).request("GET", probe, status)
				break
			except OSError:
				time.sleep(0.05)
		else:
			code = process.poll()
			reason = f"timeout on {probe}" if code is None else f"exit code {code}"
			if os.name == "nt" and code is not None:
				reason += f" (0x{code & 0xFFFFFFFF:08X})"
			raise RuntimeError(f"{binary} failed to start: {reason}")
		yield port
	except Exception:
		print(log.read_text(encoding="utf-8", errors="replace")[-2000:])
		raise
	finally:
		if process.poll() is None:
			process.terminate()
			try:
				process.wait(timeout=3)
			except subprocess.TimeoutExpired:
				process.kill()
				process.wait()


@contextmanager
def planner(binaries, database):
	check_binaries(binaries)
	with ExitStack() as stack:
		work = Path(stack.enter_context(TemporaryDirectory(prefix="planner-")))
		create_users_db(work)
		db, execute = stack.enter_context(database(work))
		notifier = stack.enter_context(ThreadingHTTPServer((HOST, 0), NotifierProxy))
		notifier.status = 202
		notifier.requests = []
		notifier.deliveries = queue.Queue()
		notifier.delivery_status = 202
		threading.Thread(target=notifier.serve_forever, daemon=True).start()
		stack.callback(notifier.shutdown)

		addresses = {}

		def start(name, cfg, path, env=None):
			port = stack.enter_context(service(binaries, work, name, cfg, path, env=env))
			addresses[name] = f"http://{HOST}:{port}"

		users = config("users")
		users["db_clients"][0]["filename"] = "users.sqlite"
		users["custom_config"].update(sign_keys=[], rtoken_cookie="")
		users["redis_clients"] = []
		start("users", users, "/api/users/status")

		frontend = config("frontend")
		static = work / "static"
		static.mkdir()
		for asset in (ROOT / "services/frontend/static").iterdir():
			if asset.is_file():
				shutil.copyfile(asset, static / asset.name)
		frontend["app"]["document_root"] = static.as_posix()
		start("frontend", frontend, "/calendar")
		start("scheduler", config("scheduler"), "/api/scheduler/status")

		inbox = config("notifier")
		if db["rdbms"] == "postgresql":
			inbox["db_clients"] = [dict(db, dbname="notifications", name="default", number_of_connections=1)]
		else:
			inbox["db_clients"][0]["filename"] = "notifier.sqlite"
		inbox["custom_config"]["fcm"]["enabled"] = False
		env = None
		if OPENSSL:
			notifier.firebase, env = configure_firebase(stack, work, inbox)
		start("notifier", inbox, "/api/notifier/status", env=env)
		notifier.client = Client(inbox["listeners"][0]["port"])

		calendars = config("calendars")
		calendars["db_clients"] = [dict(db, name="default", number_of_connections=1)]
		proxy_url = f"http://{HOST}:{notifier.server_port}"
		calendars["custom_config"]["notifier"]["address"] = proxy_url
		plugins = {p["name"]: p["config"] for p in calendars["plugins"]}
		poller = plugins["api::calendars::ruz::poller"]
		poller["host"] = proxy_url
		poller["sync"].update(on_startup=False, days_before=0, days_after=1, static=[], pre_lesson=[])
		poller["min_request_interval_seconds"] = 0.01
		relay = plugins["api::calendars::outbox_relay"]
		relay["notifier"]["host"] = proxy_url
		relay["retry_minutes"] = 0.005
		start("calendars", calendars, "/api/calendars/sources")

		gateway = config("gateway")
		proxy = next(p for p in gateway["plugins"] if p["name"] == "api::gateway::proxy_plugin")
		for name, link in proxy["config"]["links"].items():
			link["address"] = addresses[name]
		port = stack.enter_context(service(binaries, work, "gateway", gateway, "/api/calendars/calendars", 401))
		yield port, execute, notifier
