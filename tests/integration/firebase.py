import base64
import json
import os
import queue
import shutil
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs

from database import HOST


OPENSSL = shutil.which("openssl")
if not OPENSSL and os.name == "nt":
	executable = Path(os.environ["ProgramFiles"]) / "Git/usr/bin/openssl.exe"
	if executable.is_file():
		OPENSSL = str(executable)


def decode(part):
	return base64.urlsafe_b64decode(part + "=" * (-len(part) % 4))


class Firebase(BaseHTTPRequestHandler):
	protocol_version = "HTTP/1.1"

	def reply(self, status, data):
		payload = json.dumps(data).encode()
		self.send_response(status)
		self.send_header("Content-Type", "application/json")
		self.send_header("Content-Length", str(len(payload)))
		self.end_headers()
		self.wfile.write(payload)

	def do_POST(self):
		body = self.rfile.read(int(self.headers["Content-Length"]))
		if self.path == "/token":
			form = parse_qs(body.decode())
			header, claims, signature = form["assertion"][0].split(".")
			work = self.server.work
			(work / "signature").write_bytes(decode(signature))
			verified = subprocess.run([OPENSSL, "dgst", "-sha256", "-verify", "public.pem",
				"-signature", "signature"], cwd=work, input=f"{header}.{claims}".encode(),
				stdout=subprocess.DEVNULL)
			if verified.returncode or form["grant_type"] != ["urn:ietf:params:oauth:grant-type:jwt-bearer"]:
				return self.reply(400, {})
			self.server.grants.append((json.loads(decode(header)), json.loads(decode(claims))))
			return self.reply(200, {"access_token": f"test-{len(self.server.grants)}", "expires_in": 3600})

		if self.path != "/v1/projects/planner-test/messages:send":
			return self.reply(404, {})
		self.server.messages.put((self.headers.get("Authorization"), json.loads(body)["message"]))
		try:
			status = self.server.responses.get_nowait()
		except queue.Empty:
			status = 200
		if status == 404:
			return self.reply(404, {"error": {"details": [{
				"@type": "type.googleapis.com/google.firebase.fcm.v1.FcmError", "errorCode": "UNREGISTERED"}]}})
		self.reply(status, {"name": "projects/planner-test/messages/test"} if status == 200 else {})

	def log_message(self, *args):
		pass

	def handle(self):
		try:
			super().handle()
		except ConnectionResetError:
			pass


def configure_firebase(stack, work, cfg):
	server = stack.enter_context(ThreadingHTTPServer((HOST, 0), Firebase))
	server.work = work
	server.grants = []
	server.messages = queue.Queue()
	server.responses = queue.Queue()
	threading.Thread(target=server.serve_forever, daemon=True).start()
	stack.callback(server.shutdown)

	subprocess.run([OPENSSL, "genpkey", "-algorithm", "RSA", "-out", "test.pem",
		"-pkeyopt", "rsa_keygen_bits:2048"], cwd=work, stderr=subprocess.DEVNULL, check=True)
	subprocess.run([OPENSSL, "pkey", "-in", "test.pem", "-pubout", "-out", "public.pem"],
		cwd=work, check=True)
	credentials = work / "test-account.json"
	credentials.write_text(json.dumps({
		"type": "service_account", "client_email": "notifications@example.invalid",
		"project_id": "planner-test", "private_key_id": "test-key",
		"private_key": (work / "test.pem").read_text(encoding="ascii")
	}), encoding="utf-8")
	cfg["custom_config"]["fcm"].update(enabled=True, emulator_port=server.server_port)
	return server, dict(os.environ, GOOGLE_APPLICATION_CREDENTIALS=str(credentials))
