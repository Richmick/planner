import argparse
import sys
import unittest
from contextlib import ExitStack
from pathlib import Path

import database
from firebase import OPENSSL
from services import Client, planner


CALENDARS = "/api/calendars/calendars"
EVENTS = "/api/calendars/events"
SOURCES = "/api/calendars/sources"
NOTIFIER = "/api/notifier/events"


def register(port, nickname):
	client = Client(port)
	credentials = {"nickname": nickname, "password": "planner-integration-123"}
	client.request("POST", "/api/auth/logup", 204, dict(credentials, email=f"{nickname}@example.test"))
	profile = client.request("POST", "/api/login", 200, dict(credentials, remember_me=False))
	client.user_id = int(profile["id"])
	return client


class PlannerTests(unittest.TestCase):
	@classmethod
	def setUpClass(cls):
		stack = ExitStack()
		cls.addClassCleanup(stack.close)
		cls.port, execute, cls.notifier = stack.enter_context(planner(binaries, backend))
		cls.execute = staticmethod(execute)
		cls.owner = register(cls.port, "owner")
		cls.guest = register(cls.port, "guest")
		cls.supervisor = register(cls.port, "supervisor")
		cls.owner.request("POST", SOURCES, 201, {"type_id": "manual", "description": "Manual"})

	def calendar(self, visibility="protected"):
		data = {"source_type": "manual", "name": "Test", "external_id": self._testMethodName}
		cid = int(self.owner.request("POST", CALENDARS, 201, data)["calendar_id"])
		self.execute(f"UPDATE calendars SET visibility = '{visibility}' WHERE id = {cid};")
		return cid

	def grant(self, actor, cid, recipient, level, status=204):
		actor.request("POST", f"{CALENDARS}/{cid}/access", status,
			{"user_id": recipient.user_id, "access": level})

	def subscriptions(self, client):
		return [row["calendar_id"] for row in client.request("GET", CALENDARS)]

	def inbox(self, client, cid):
		return [row for row in client.request("GET", NOTIFIER) if row["calendar_id"] == cid]

	def events(self, client, cid, suffix="/active"):
		return {row["name"]: row for row in client.request("GET", EVENTS + suffix)
			if row["calendar_id"] == cid}

	def test_session(self):
		client = Client(self.port)
		client.request("GET", CALENDARS, 401, headers={"user-id": str(self.owner.user_id)})
		client.request("POST", "/api/login", 400, {"nickname": "owner", "password": "invalid"})
		client.request("GET", CALENDARS, 401)
		client = register(self.port, "session")
		self.assertIn("PLANNER-SESSID", client.cookies)
		profile = client.request("GET", f"/api/users/{client.user_id}")
		self.assertEqual(profile, {"nickname": "session", "email": "session@example.test"})
		client.request("POST", "/api/logout", 204)
		client.request("GET", CALENDARS, 401)
		self.owner.request("GET", CALENDARS)

	def test_frontend(self):
		anonymous = Client(self.port)
		page = anonymous.request("GET", "/calendar")
		for name in ("schedule.js", "schedule-sync.js", "push.js", "notifications.js"):
			self.assertIn(f'src="/{name}"'.encode(), page)
			script = anonymous.request("GET", "/" + name)
			self.assertEqual(script, (database.ROOT / "services/frontend/static" / name).read_bytes())
		worker = anonymous.request("GET", "/firebase-messaging-sw.js?projectId=planner-test")
		self.assertIn(b"firebase.messaging()", worker)

	def test_scheduler(self):
		path = "/api/scheduler/calculate"
		events = [{"id": 13}, {"id": 91}]
		Client(self.port).request("POST", path, 401, events)
		self.owner.request("POST", path, 400, [{}])
		result = self.owner.request("POST", path, 200, events)
		self.assertCountEqual([row["id"] for row in result], [13, 91])

	def test_public_subscription(self):
		data = {"source_type": "manual", "external_id": "shared", "name": "Original"}
		cid = self.owner.request("POST", CALENDARS, 201, data)["calendar_id"]
		self.assertNotIn(cid, self.subscriptions(self.guest))
		calendar = self.guest.request("GET", f"{CALENDARS}/{cid}")
		self.assertEqual(calendar["visibility"], "public")
		for _ in range(2):
			saved = self.guest.request("POST", CALENDARS, 201, dict(data, name="Changed"))
			self.assertEqual(saved["calendar_id"], cid)
		self.assertEqual(self.subscriptions(self.guest).count(cid), 1)
		self.assertEqual(self.owner.request("GET", f"{CALENDARS}/{cid}")["metadata"]["name"], "Original")

	def test_private_calendar(self):
		cid = self.calendar("private")
		path = f"{CALENDARS}/{cid}"
		self.assertEqual(self.owner.request("GET", path)["visibility"], "private")
		hidden = self.guest.request("GET", path, 404, headers={"user-id": str(self.owner.user_id)})
		self.assertEqual(hidden, self.guest.request("GET", f"{CALENDARS}/999999", 404))
		self.grant(self.owner, cid, self.guest, "r", 403)

	def test_delegated_access(self):
		cid = self.calendar()
		self.guest.request("GET", f"{CALENDARS}/{cid}", 403)
		self.grant(self.owner, cid, self.guest, "owner", 400)
		self.grant(self.guest, cid, self.guest, "s", 403)
		self.assertNotIn(cid, self.subscriptions(self.guest))
		self.grant(self.owner, cid, self.supervisor, "s")
		self.grant(self.supervisor, cid, self.guest, "w")
		self.assertIn(cid, self.subscriptions(self.guest))
		self.guest.request("GET", f"{CALENDARS}/{cid}")
		self.grant(self.guest, cid, self.guest, "s", 403)

	def test_visibility_change_revokes_access(self):
		cid = self.calendar()
		self.execute(f"INSERT INTO events(calendar_id, name) VALUES ({cid}, 'hidden');")
		self.grant(self.owner, cid, self.guest, "r")
		self.assertIn("hidden", self.events(self.guest, cid))
		for visibility, status in [("private", 404), ("protected", 403)]:
			self.execute(f"UPDATE calendars SET visibility = '{visibility}' WHERE id = {cid};")
			self.guest.request("GET", f"{CALENDARS}/{cid}", status)
			self.assertNotIn(cid, self.subscriptions(self.guest))
			self.assertEqual(self.events(self.guest, cid), {})

	def test_access_request(self):
		cid = self.calendar()
		payload = {"calendar_id": cid, "user_id": self.guest.user_id, "event": "access-request", "access": "r"}
		self.notifier.requests.clear()
		self.owner.request("POST", NOTIFIER, 403, payload)
		self.guest.request("POST", NOTIFIER, 400, dict(payload, access="owner"))
		self.assertEqual(self.notifier.requests, [])
		self.guest.request("POST", NOTIFIER, 202, dict(payload, extra=True),
			headers={"recipient-id": str(self.guest.user_id)})
		self.assertEqual(self.inbox(self.guest, cid), [])
		notification, = self.inbox(self.owner, cid)
		self.assertEqual({key: notification[key] for key in payload}, payload)
		self.guest.request("GET", f"{CALENDARS}/{cid}", 403)
		self.grant(self.owner, cid, self.guest, "r")
		self.guest.request("POST", NOTIFIER, 409, payload)
		self.assertEqual(self.notifier.requests, [(NOTIFIER, payload)])

	def test_notifier_failure(self):
		cid = self.calendar()
		self.addCleanup(setattr, self.notifier, "status", self.notifier.status)
		self.notifier.status = 503
		self.guest.request("POST", NOTIFIER, 502,
			{"calendar_id": cid, "user_id": self.guest.user_id, "event": "access-request", "access": "w"})
		self.assertNotIn(cid, self.subscriptions(self.guest))
		self.assertEqual(self.inbox(self.owner, cid), [])

	def test_notifier_validation(self):
		Client(self.port).request("GET", NOTIFIER, 401)
		self.guest.request("POST", "/api/notify", 404, {})
		self.notifier.client.request("GET", NOTIFIER, 401)
		self.notifier.client.request("POST", NOTIFIER, 403, {})
		self.notifier.client.request("POST", NOTIFIER, 400, {"calendar_id": 1}, {"recipient-id": "1"})
		self.notifier.client.request("POST", "/api/notify", 400, {"calendar_id": 1}, {"recipient-id": "1"})

	@unittest.skipUnless(OPENSSL, "OpenSSL CLI required to generate temporary credentials")
	def test_fcm_delivery(self):
		fcm = self.notifier.firebase
		path = "/api/notifier/devices"
		device = {"fid": "c123456789012345678901"}
		config = self.owner.request("GET", "/api/notifier/config")
		self.assertEqual(set(config), {"appId", "apiKey", "messagingSenderId", "projectId", "vapidKey"})
		self.assertEqual(config["projectId"], "planner-test")
		Client(self.port).request("PUT", path, 401, device)
		self.owner.request("PUT", path, 400, {"fid": "invalid"})
		self.owner.request("PUT", path, 204, device, {"user-id": str(self.guest.user_id)})
		self.addCleanup(self.owner.request, "DELETE", path, 204, device)
		self.owner.request("PUT", path, 204, device)
		self.guest.request("PUT", path, 409, device)
		self.guest.request("DELETE", path, 204, device)

		cid = self.calendar()
		fcm.responses.put(401)
		self.guest.request("POST", NOTIFIER, 202,
			{"calendar_id": cid, "user_id": self.guest.user_id, "event": "access-request", "access": "r"})
		first, message = fcm.messages.get(timeout=6)
		second, retry = fcm.messages.get(timeout=6)
		self.assertEqual((first, second), ("Bearer test-1", "Bearer test-2"))
		self.assertEqual(message, retry)
		self.assertEqual(message["fid"], device["fid"])
		self.assertEqual(message["data"], {"notification_id": str(self.inbox(self.owner, cid)[0]["id"])})
		for header, claims in fcm.grants:
			self.assertEqual(header["alg"], "RS256")
			self.assertEqual(claims["iss"], "notifications@example.invalid")
			self.assertEqual(claims["aud"], "https://oauth2.googleapis.com/token")
			self.assertEqual(claims["scope"], "https://www.googleapis.com/auth/firebase.messaging")
			self.assertEqual(claims["exp"] - claims["iat"], 3600)

		headers = {"recipient-id": str(self.owner.user_id), "idempotency-key": "push-retry"}
		change = {"calendar_type": "ruz", "change": "update", "calendar_id": cid, "event_id": 1}
		fcm.responses.put(404)
		for _ in range(2):
			self.notifier.client.request("POST", "/api/notify", 202, change, headers)
		cached, update = fcm.messages.get(timeout=6)
		self.assertEqual(cached, second)
		self.assertEqual(len(fcm.grants), 2)
		self.assertNotEqual(message["notification"], update["notification"])
		self.assertEqual(len(self.inbox(self.owner, cid)), 2)
		# The next delivery is a barrier for handling UNREGISTERED.
		other = {"token": "another-device"}
		self.owner.request("PUT", path, 204, other)
		self.addCleanup(self.owner.request, "DELETE", path, 204, other)
		headers["idempotency-key"] = "next"
		fcm.responses.put(503)
		self.notifier.client.request("POST", "/api/notify", 202, change, headers)
		attempt = fcm.messages.get(timeout=6)
		self.assertEqual(attempt[1]["token"], other["token"])
		self.assertEqual(fcm.messages.get(timeout=16), attempt)
		self.assertEqual(len(fcm.grants), 2)
		# The retry confirms the dispatcher has logged the previous attempts.
		log = (fcm.work / "notifier.log").read_text(encoding="utf-8", errors="replace")
		for marker in ("FCM dispatcher started, endpoint=emulator", "FCM OAuth token obtained",
				"FCM returned HTTP 401", "FCM accepted message", "UNREGISTERED",
				"FCM returned HTTP 503", "FCM retry scheduled in 10s"):
			self.assertTrue(marker in log, f"Missing Notifier diagnostic: {marker}")
		for secret in (device["fid"], other["token"], first, second, "PRIVATE KEY", "assertion="):
			self.assertFalse(secret in log, "Notifier logged private push data")
		self.guest.request("PUT", path, 204, device)
		self.guest.request("DELETE", path, 204, device)
		self.owner.request("PUT", path, 204, device)

	def test_ruz_subscription(self):
		result = self.owner.request("POST", CALENDARS, 201, {"source_type": "ruz", "name": "Test/101"})
		cid = result["calendar_id"]
		self.assertEqual(result["external_id"], "101")
		change = self.notifier.deliveries.get(timeout=5)
		self.assertEqual(change["payload"]["calendar_id"], cid)
		self.assertEqual(change["payload"]["change"], "insert")
		self.assertEqual(set(self.events(self.owner, cid)), {"Lecture"})
		self.assertEqual(self.inbox(self.owner, cid)[0]["event_id"], change["payload"]["event_id"])

		self.execute(f"INSERT INTO subscriptions(calendar_id, user_id) VALUES ({cid}, {self.guest.user_id});")
		lesson = self.events(self.guest, cid)["Lecture"]
		slot = {"start": None, "minutes": 90, "fixed": False}
		update = {"event_id": lesson["event_id"], "version": lesson["version"], "revision": 0, "slots": [slot]}
		self.guest.request("PATCH", EVENTS, 204, {"user_id": self.guest.user_id, "events": [update]})
		self.assertEqual(self.events(self.guest, cid)["Lecture"]["scheduled"], [])
		self.assertEqual(self.events(self.owner, cid)["Lecture"]["scheduled"], lesson["scheduled"])

		# Only a change to the original lesson should reach the outbox.
		self.execute(f"UPDATE events SET name = 'Seminar', version = version + 1 WHERE id = {lesson['event_id']};")
		notice = self.notifier.deliveries.get(timeout=5)["payload"]
		self.assertEqual((notice["change"], notice["name"]), ("update", "Seminar"))
		self.assertEqual(self.events(self.guest, cid)["Seminar"]["scheduled"], [])
		self.guest.request("PATCH", EVENTS, 409, {"user_id": self.guest.user_id, "events": [dict(update, revision=1)]})

	def test_outbox_retry(self):
		cid = self.calendar()
		self.notifier.delivery_status = 503
		self.execute(f"""
			UPDATE calendars SET type_id = 'ruz', external_id = '123' WHERE id = {cid};
			INSERT INTO subscriptions(calendar_id, user_id) VALUES ({cid}, {self.guest.user_id});
			INSERT INTO events(calendar_id, external_id, name) VALUES ({cid}, 'lesson-1', 'Lecture');
		""")
		first = self.notifier.deliveries.get(timeout=5)
		retry = self.notifier.deliveries.get(timeout=5)
		self.assertEqual(retry, first)
		self.assertEqual(first["payload"]["change"], "insert")
		self.assertEqual(first["payload"]["calendar_id"], cid)
		event_id = self.events(self.owner, cid)["Lecture"]["event_id"]
		self.assertEqual(first["payload"]["event_id"], event_id)
		self.grant(self.owner, cid, self.supervisor, "s")
		self.owner.request("DELETE", f"{EVENTS}/{event_id}", 204)
		deleted = self.notifier.deliveries.get(timeout=5)
		self.assertEqual(self.notifier.deliveries.get(timeout=5), deleted)
		self.assertNotEqual(deleted["id"], first["id"])
		self.assertEqual(deleted["payload"]["change"], "delete")
		self.assertEqual(deleted["payload"]["event_id"], event_id)
		self.assertEqual([row["change"] for row in self.inbox(self.owner, cid)], ["delete", "insert"])
		self.assertEqual([row["change"] for row in self.inbox(self.supervisor, cid)], ["delete"])
		self.assertEqual(self.inbox(self.guest, cid), [])

	def test_delete_event(self):
		cid = self.calendar()
		self.execute(f"INSERT INTO events(calendar_id, name) VALUES ({cid}, 'task');")
		event = self.events(self.owner, cid)["task"]
		self.assertTrue(event["can_delete"])
		path = f"{EVENTS}/{event['event_id']}"
		self.guest.request("DELETE", path, 404)
		self.grant(self.owner, cid, self.guest, "r")
		self.assertFalse(self.events(self.guest, cid)["task"]["can_delete"])
		self.guest.request("DELETE", path, 403)
		self.grant(self.owner, cid, self.guest, "w")
		self.assertTrue(self.events(self.guest, cid)["task"]["can_delete"])
		self.guest.request("DELETE", path, 204)
		self.assertEqual(self.events(self.owner, cid), {})
		self.guest.request("DELETE", path, 404)

	def test_personal_schedule(self):
		body = {"user_id": self.owner.user_id, "client_id": "first-task", "name": "Review"}
		Client(self.port).request("POST", EVENTS, 401, body)
		self.guest.request("POST", EVENTS, 403, body)
		created = self.owner.request("POST", EVENTS, 201, body)
		self.assertEqual(self.owner.request("POST", EVENTS, 201, body), created)
		cid, eid = created["calendar_id"], created["event_id"]
		calendar = self.owner.request("GET", f"{CALENDARS}/{cid}")
		self.assertEqual(calendar["metadata"]["name"], "Личные задачи")
		self.assertEqual(calendar["visibility"], "private")
		self.guest.request("GET", f"{CALENDARS}/{cid}", 404)
		self.assertEqual(self.events(self.guest, cid), {})
		self.assertEqual(self.events(self.owner, cid)["Review"]["scheduled"], [])
		slot = {"start": "2030-01-02T10:00:00.000Z", "minutes": 45, "fixed": True,
			"after": "2030-01-02T09:00:00.000Z", "before": "2030-01-02T10:45:00.000Z"}
		change = {"event_id": eid, "version": 1, "revision": 0, "slots": [slot]}
		update = {"user_id": self.owner.user_id, "events": [change]}
		self.guest.request("PATCH", EVENTS, 404, dict(update, user_id=self.guest.user_id))
		self.owner.request("PATCH", EVENTS, 204, update)
		self.owner.request("PATCH", EVENTS, 409, update)
		second = Client(self.port)
		second.request("POST", "/api/login", 200, {"nickname": "owner", "password": "planner-integration-123"})
		day = "?from=2030-01-02&to=2030-01-02"
		event = self.events(second, cid, day)["Review"]
		self.assertEqual(event["planner"], {"revision": 1, "slots": [slot]})
		self.assertEqual(event["scheduled"], [{"start": slot["start"], "end": slot["before"]}])
		change["revision"] = 1
		for bad in [dict(slot, minutes=46), dict(slot, start=None), dict(slot, start="bad date")]:
			second.request("PATCH", EVENTS, 400, dict(update, events=[dict(change, slots=[bad])]))
		change["slots"] = [dict(slot, start=None, fixed=False)]
		second.request("PATCH", EVENTS, 204, update)
		self.assertEqual(self.events(self.owner, cid, day), {})
		self.assertEqual(self.events(self.owner, cid)["Review"]["planner"]["slots"], change["slots"])
		second.request("DELETE", f"{EVENTS}/{eid}", 204)
		self.assertEqual(self.events(self.owner, cid), {})

	def test_personal_overrides(self):
		cid = self.calendar()
		self.grant(self.owner, cid, self.guest, "r")
		self.execute(f"""
			INSERT INTO events(calendar_id, name, finish_before) VALUES ({cid}, 'shared', '2030-01-02T11:00:00Z');
			INSERT INTO events(calendar_id, name, base_restrictions) VALUES ({cid}, 'fixed', '{{"fixed":true}}');
		""")
		events = self.events(self.guest, cid)
		slot = {"start": "2030-01-02T10:30:00.000Z", "minutes": 30, "fixed": False}
		change = {"event_id": events["shared"]["event_id"], "version": 1, "revision": 0, "slots": [slot]}
		update = {"user_id": self.guest.user_id, "events": [change]}
		batch = [change, dict(change, event_id=events["fixed"]["event_id"])]
		self.guest.request("PATCH", EVENTS, 403, dict(update, events=batch))
		self.assertEqual(self.events(self.guest, cid), events)
		slot["minutes"] = 31
		self.guest.request("PATCH", EVENTS, 400, update)
		slot["minutes"] = 30
		self.guest.request("PATCH", EVENTS, 204, update)
		self.assertEqual(self.events(self.guest, cid)["shared"]["scheduled"][0]["start"], slot["start"])
		self.assertEqual(self.events(self.owner, cid)["shared"]["scheduled"], [])

	def test_active_events_and_date_range(self):
		cid = self.calendar()
		self.execute(f"""
			INSERT INTO events(calendar_id, name, start_after, finish_before)
			VALUES ({cid}, 'pool', '2030-01-02T10:00:00Z', '2030-01-02T11:00:00Z');
			INSERT INTO events(calendar_id, name, global_scheduled, finished) VALUES
				({cid}, 'night', '[{{"start":"2030-01-01T22:00:00Z","end":"2030-01-01T23:00:00Z"}}]', FALSE),
				({cid}, 'done', '[{{"start":"2030-01-02T06:00:00Z","end":"2030-01-02T07:00:00Z"}}]', TRUE);
		""")
		active = self.events(self.owner, cid)
		self.assertEqual(set(active), {"pool", "night"})
		self.assertEqual(active["pool"]["scheduled"], [])
		self.assertTrue(active["pool"]["start_after"].startswith("2030-01-02T10:00:00"))
		self.assertTrue(active["pool"]["finish_before"].startswith("2030-01-02T11:00:00"))
		day = self.events(self.owner, cid, "?from=2030-01-02&to=2030-01-02")
		self.assertEqual(set(day), {"night", "done"})
		self.assertTrue(day["done"]["finished"])
		self.assertEqual(self.events(self.owner, cid, "?from=2030-01-01&to=2030-01-01"), {})
		self.owner.request("GET", EVENTS + "?from=2030-01-02&to=2030-01-01", 400)


if __name__ == "__main__":
	parser = argparse.ArgumentParser()
	parser.add_argument("binaries", type=Path)
	parser.add_argument("--postgres", action="store_true")
	args, tests = parser.parse_known_args()
	binaries = args.binaries.resolve()
	backend = database.postgres if args.postgres else database.sqlite
	unittest.main(argv=[sys.argv[0], *tests], verbosity=2)
