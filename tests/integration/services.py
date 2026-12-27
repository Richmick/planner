import json
import os
import queue
import re
import shutil
import subprocess
import threading
import time
from contextlib import ExitStack, contextmanager
from http.client import HTTPConnection
from http.cookies import SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory

from database import HOST, ROOT, create_users_db, free_port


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


class Notifier(BaseHTTPRequestHandler):
	def do_POST(self):
		body = self.rfile.read(int(self.headers["Content-Length"]))
		if self.path == "/outbox":
			self.server.deliveries.put(json.loads(body))
			status = self.server.delivery_status
			self.server.delivery_status = 201
		else:
			self.server.requests.append((self.path, json.loads(body)))
			status = self.server.status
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
def service(binaries, work, name, cfg, probe, status=200):
	port = cfg["listeners"][0]["port"]
	executable = binaries / ("planner-" + name + (".exe" if os.name == "nt" else ""))
	filename = f"{name}.json"
	(work / filename).write_text(json.dumps(cfg), encoding="utf-8")
	log = work / f"{name}.log"
	with log.open("wb") as output:
		process = subprocess.Popen([executable, filename], cwd=work, stdout=output, stderr=output)
	try:
		deadline = time.monotonic() + 10
		while process.poll() is None and time.monotonic() < deadline:
			try:
				Client(port).request("GET", probe, status)
				break
			except OSError:
				time.sleep(0.05)
		else:
			raise RuntimeError(f"{name} failed to start, exit code {process.poll()}")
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
	with ExitStack() as stack:
		work = Path(stack.enter_context(TemporaryDirectory(prefix="planner-")))
		create_users_db(work)
		db, execute = stack.enter_context(database(work))
		notifier = stack.enter_context(ThreadingHTTPServer((HOST, 0), Notifier))
		notifier.status = 201
		notifier.requests = []
		notifier.deliveries = queue.Queue()
		notifier.delivery_status = 201
		threading.Thread(target=notifier.serve_forever, daemon=True).start()
		stack.callback(notifier.shutdown)

		addresses = {}

		def start(name, cfg, path):
			port = stack.enter_context(service(binaries, work, name, cfg, path))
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

		calendars = config("calendars")
		calendars["db_clients"] = [dict(db, name="default", number_of_connections=1)]
		custom = calendars["custom_config"]
		custom["notifier"]["address"] = f"http://{HOST}:{notifier.server_port}"
		custom["sources"]["ruz"].update(sync_on_startup=False, base_url=custom["notifier"]["address"])
		relay = next(p for p in calendars["plugins"] if p["name"] == "api::calendars::outbox_relay")
		relay["config"].update(url=custom["notifier"]["address"] + "/outbox", retry_minutes=0.005)
		start("calendars", calendars, "/api/calendars/sources")

		gateway = config("gateway")
		proxy = next(p for p in gateway["plugins"] if p["name"] == "api::gateway::proxy_plugin")
		for name, link in proxy["config"]["links"].items():
			link["address"] = addresses[name]
		port = stack.enter_context(service(binaries, work, "gateway", gateway, "/api/calendars/calendars", 401))
		yield port, execute, notifier
