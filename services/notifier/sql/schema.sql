BEGIN;

CREATE TABLE IF NOT EXISTS notifications
(
	id BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	recipient_id BIGINT NOT NULL,
	source_id TEXT,
	calendar_id BIGINT NOT NULL,
	kind TEXT NOT NULL,
	requester_id BIGINT,
	access TEXT,
	event_id BIGINT,
	created_at TEXT NOT NULL,
	UNIQUE (recipient_id, source_id)
);

CREATE INDEX IF NOT EXISTS notifications_inbox ON notifications (recipient_id, id DESC);

CREATE TABLE IF NOT EXISTS push_devices
(
	id BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	user_id BIGINT NOT NULL,
	target TEXT NOT NULL UNIQUE,
	target_type TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS devices_user ON push_devices (user_id);

CREATE TABLE IF NOT EXISTS push_queue
(
	notification_id BIGINT NOT NULL REFERENCES notifications(id) ON DELETE CASCADE,
	device_id BIGINT NOT NULL REFERENCES push_devices(id) ON DELETE CASCADE,
	attempts INTEGER NOT NULL DEFAULT 0,
	next_attempt BIGINT NOT NULL DEFAULT 0,
	PRIMARY KEY (notification_id, device_id)
);

CREATE INDEX IF NOT EXISTS push_pending ON push_queue (next_attempt, notification_id);

COMMIT;
