import os
import secrets
import socket
import sqlite3
import subprocess
from contextlib import closing, contextmanager
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "services/calendars/sql"
NOTIFIER = ROOT / "services/notifier"
HOST = "127.0.0.1"


def free_port():
	with socket.socket() as sock:
		sock.bind((HOST, 0))
		return sock.getsockname()[1]


def create_users_db(work):
	seed = ROOT / "services/users/users.sqlite"
	with closing(sqlite3.connect(seed.as_uri() + "?mode=ro", uri=True)) as source:
		schema = source.execute("SELECT sql FROM sqlite_master WHERE name = 'profiles'").fetchone()[0]
	with closing(sqlite3.connect(work / "users.sqlite")) as db:
		db.execute(schema)


@contextmanager
def sqlite(work):
	with closing(sqlite3.connect(work / "notifier.sqlite")) as db:
		db.executescript((NOTIFIER / "sql/schema.sqlite.sql").read_text(encoding="utf-8-sig"))
		seed = NOTIFIER / "notifier.sqlite"
		with closing(sqlite3.connect(seed.as_uri() + "?mode=ro", uri=True)) as source:
			query = "SELECT name, sql FROM sqlite_master WHERE name NOT LIKE 'sqlite_%' ORDER BY name"
			if source.execute(query).fetchall() != db.execute(query).fetchall():
				raise RuntimeError("notifier.sqlite does not match sql/schema.sqlite.sql")
	with closing(sqlite3.connect(work / "calendars.sqlite")) as db:
		db.executescript((SCHEMAS / "schema.sqlite.sql").read_text(encoding="utf-8-sig"))
		yield {"rdbms": "sqlite3", "filename": "calendars.sqlite",
			"initialization_queries": ["PRAGMA foreign_keys = ON"]}, db.executescript


@contextmanager
def postgres(work):
	port = free_port()
	password = secrets.token_hex(20)
	(work / "password").write_text(password + "\n", encoding="ascii")
	subprocess.run(["initdb", "-D", "pgdata", "-U", "postgres", "-E", "UTF8", "--no-locale",
		"--auth-host=scram-sha-256", "--auth-local=trust", "--pwfile=password"],
		cwd=work, check=True, stdout=subprocess.DEVNULL)
	control = ["pg_ctl", "-D", "pgdata", "-w", "-t", "20"]
	options = f"-h {HOST} -p {port} -c unix_socket_directories="
	subprocess.run([*control, "-l", "postgres.log", "-o", options, "start"], cwd=work, check=True)
	try:
		def execute(sql, dbname="postgres"):
			subprocess.run(["psql", "-Xq", "-v", "ON_ERROR_STOP=1", "-h", HOST,
				"-p", str(port), "-U", "postgres", "-d", dbname], cwd=work,
				input=sql, encoding="utf-8", check=True,
				env=dict(os.environ, PGPASSWORD=password, PGCLIENTENCODING="UTF8"))

		execute((SCHEMAS / "schema.sql").read_text(encoding="utf-8-sig"))
		execute("CREATE DATABASE notifications;")
		execute((NOTIFIER / "sql/schema.sql").read_text(encoding="utf-8-sig"), "notifications")
		yield {"rdbms": "postgresql", "host": HOST, "port": port, "dbname": "postgres",
			"user": "postgres", "passwd": password}, execute
	finally:
		subprocess.run([*control, "-m", "fast", "stop"], cwd=work, check=True)
