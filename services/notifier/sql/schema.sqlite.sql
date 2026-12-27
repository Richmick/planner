PRAGMA foreign_keys = ON;
BEGIN;

CREATE TABLE IF NOT EXISTS notifications
(
	id INTEGER PRIMARY KEY,
	recipient_id INTEGER NOT NULL,
	source_id TEXT,
	calendar_id INTEGER NOT NULL,
	kind TEXT NOT NULL,
	requester_id INTEGER,
	access TEXT,
	event_id INTEGER,
	created_at TEXT NOT NULL,
	UNIQUE (recipient_id, source_id)
);

CREATE INDEX IF NOT EXISTS notifications_inbox ON notifications (recipient_id, id DESC);

CREATE TABLE IF NOT EXISTS push_devices
(
	id INTEGER PRIMARY KEY AUTOINCREMENT,
	user_id INTEGER NOT NULL,
	target TEXT NOT NULL UNIQUE,
	target_type TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS devices_user ON push_devices (user_id);

CREATE TABLE IF NOT EXISTS push_queue
(
	notification_id INTEGER NOT NULL REFERENCES notifications(id) ON DELETE CASCADE,
	device_id INTEGER NOT NULL REFERENCES push_devices(id) ON DELETE CASCADE,
	attempts INTEGER NOT NULL DEFAULT 0,
	next_attempt INTEGER NOT NULL DEFAULT 0,
	PRIMARY KEY (notification_id, device_id)
);

CREATE INDEX IF NOT EXISTS push_pending ON push_queue (next_attempt, notification_id);

COMMIT;
