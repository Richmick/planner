# 6 Database design

[Project report](../README.md#6-database-design) · [API](api.md) · [6.1 Relationships](#61-relationships) · [6.2 Users](#62-users) · [6.3 Calendars](#63-calendars) · [6.4 Notifier](#64-notifier) · [6.5 Query plans](#65-query-plans-and-latency)

Users owns [users.sqlite](../services/users/users.sqlite). Calendars uses
[PostgreSQL 18+](../services/calendars/sql/001_schema.sql) or
[SQLite](../services/calendars/sql/001_schema.sqlite.sql). IDs cross service
boundaries through the [API](api.md). Calendars stores profile IDs without a
foreign key to the Users database.

## 6.1 Relationships

Solid lines represent database foreign keys. Dotted lines show logical links
to the account that owns a calendar, subscribes, holds a grant or overrides an
event. A public calendar may have no owner.

```mermaid
erDiagram
    profiles |o..o{ calendars : owns
    profiles ||..o{ subscriptions : follows
    profiles ||..o{ calendar_access : holds
    profiles ||..o{ event_overrides : customizes
    calendar_types ||--o{ calendars : classifies
    calendars ||--o{ subscriptions : has
    calendars ||--o{ calendar_access : authorizes
    calendars ||--o{ events : contains
    events ||--o{ event_overrides : allows

    profiles {
        INTEGER id PK
        TEXT nickname UK
        TEXT email UK
    }
    calendar_types {
        VARCHAR id PK
        TEXT description
    }
    calendars {
        BIGINT id PK
        VARCHAR type_id FK
        VARCHAR external_id
        BIGINT owner_id
        VARCHAR visibility
    }
    subscriptions {
        BIGINT user_id PK
        BIGINT calendar_id PK,FK
    }
    calendar_access {
        BIGINT calendar_id PK,FK
        BIGINT user_id PK
        VARCHAR visibility FK
        TEXT access
    }
    events {
        BIGINT id PK
        BIGINT calendar_id FK
        VARCHAR external_id
        TEXT name
        JSONB global_scheduled
    }
    event_overrides {
        BIGINT id PK
        BIGINT event_id FK
        BIGINT user_id
        JSONB local_scheduled
    }
```

The diagram shows selected columns. The definitions below include all fields
of the profile, event and personal override tables.

## 6.2 Users

The SQLite seed defines one application table, `profiles`. SQLite manages
the auto-increment sequence.

```sql
CREATE TABLE profiles (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    nickname TEXT UNIQUE NOT NULL,
    password TEXT NOT NULL,
    email TEXT UNIQUE NOT NULL,
    last_activity INTEGER,
    subscribes TEXT
) STRICT;
```

Registration writes the nickname, email and a libsodium password hash.
`GET /api/users/{id}` returns only the nickname and email. The nullable
`last_activity` and `subscribes` fields are not required at registration.
Calendar membership is stored in `subscriptions`. Refresh token state uses
Redis when configured.

## 6.3 Calendars

Each calendar belongs to a source type. `UNIQUE (type_id, external_id)`
identifies the same calendar across repeated subscriptions. A source
calendar can contain many events. Deleting the calendar cascades to its
events, subscriptions and grants. Deleting an event removes its overrides.

| Table | Key | Other fields and constraints |
| --- | --- | --- |
| `calendar_types` | `id` | Source ID up to 7 characters and required `description` |
| `calendars` | `id` | `type_id`, `external_id`, `metadata`, `created_at`, `visibility` and `owner_id`. Private and protected calendars require an owner |
| `subscriptions` | `(user_id, calendar_id)` | `subscribed_at` and `settings`, initially an empty object |
| `calendar_access` | `(calendar_id, user_id)` | `access` is `r`, `w` or `s`. Generated `visibility` is always `protected` |
| `outbox_events` | `id` | UUIDv7 and a JSON `payload` recording an imported lesson change |

The composite foreign key `calendar_access(calendar_id, visibility)` refers
to `calendars(id, visibility)`. A trigger clears grants when a calendar leaves
protected mode. A subscription alone never restores a lost grant.

### 6.3.1 Shared events

`events` has a unique constraint on `(calendar_id, external_id)`. Local events
can have a null external ID. The index `idx_events_calendar` covers
`(calendar_id, finish_before)`. The date-range API also checks the actual
intervals inside the effective JSON schedule.

| Column | PostgreSQL | SQLite | Null allowed | Default or meaning |
| --- | --- | --- | --- | --- |
| `id` | BIGINT | INTEGER | No | Generated primary key |
| `calendar_id` | BIGINT | INTEGER | No | References `calendars.id` |
| `external_id` | VARCHAR(64) | TEXT | Yes | Up to 64 characters, assigned by the source |
| `name` | TEXT | TEXT | No | Event title |
| `global_scheduled` | JSONB | TEXT | No | Array of slots, initially `[]` |
| `source_data` | JSONB | TEXT | No | Source metadata, initially `{}` |
| `finished` | BOOLEAN | INTEGER | No | false |
| `start_after` | TIMESTAMPTZ | TEXT | Yes | Earliest start |
| `finish_before` | TIMESTAMPTZ | TEXT | Yes | Latest finish |
| `overlap` | VARCHAR(20) | TEXT | No | `inclusive` |
| `visibility` | VARCHAR(20) | TEXT | No | `all`, separate from calendar visibility |
| `interruptible` | BOOLEAN | INTEGER | No | true |
| `base_dependencies` | JSONB | TEXT | Yes | Shared dependencies |
| `base_restrictions` | JSONB | TEXT | Yes | Shared restrictions |
| `version` | INT | INTEGER | No | 1 |
| `updated_at` | TIMESTAMPTZ | TEXT | No | Current time at insertion |

### 6.3.2 Personal event overrides

`event_overrides` has at most one row per `(event_id, user_id)`.
`idx_overrides_user` covers `(user_id, updated_at)`. For a nullable override,
SQL `NULL` selects the fallback shown below. An explicit empty schedule
`[]` overrides the shared schedule.

| Column | PostgreSQL | SQLite | Null allowed | Meaning or fallback |
| --- | --- | --- | --- | --- |
| `id` | BIGINT | INTEGER | No | Generated primary key |
| `event_id` | BIGINT | INTEGER | No | References `events.id` |
| `user_id` | BIGINT | INTEGER | No | Profile ID |
| `local_scheduled` | JSONB | TEXT | Yes | Falls back to `events.global_scheduled` |
| `confirmed` | JSONB | TEXT | Yes | User confirmation data |
| `finished` | BOOLEAN | INTEGER | Yes | Falls back to `events.finished` |
| `success` | BOOLEAN | INTEGER | Yes | Falls back to false |
| `global_transform` | JSONB | TEXT | Yes | Stored separately from the returned schedule |
| `dependencies` | JSONB | TEXT | Yes | Falls back to `events.base_dependencies` |
| `restrictions` | JSONB | TEXT | Yes | Falls back to `events.base_restrictions` |
| `updated_at` | TIMESTAMPTZ | TEXT | No | Current time at insertion |

For example, the shared schedule can contain one slot.

```json
[{"start":"2026-10-24T07:00:00Z","end":"2026-10-24T08:00:00Z"}]
```

With no override, readers see this slot. A personal `local_scheduled` value
changes only that reader's `scheduled` field. SQLite represents booleans as
0 and 1 and stores the timestamps above as UTC strings. Enable
`PRAGMA foreign_keys = ON` on each SQLite connection.

### 6.3.3 Changes from RUZ

Inserting or deleting a RUZ event with an external ID writes an outbox entry.
Updates do so when `name`, `global_scheduled`, `source_data` or `finish_before`
changes. The payload retains the event ID after deletion. The outbox and the
event change commit together. Base sends the record to the configured URL and keeps it pending when the
URL is empty. The [Notifier version of the relay](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/calendars/plugins)
uses the calendar ID to look up subscribers via `idx_subscriptions_calendar`
and checks read access at delivery time. It removes the row after all eligible
recipients acknowledge it or when there are no eligible recipients.

## 6.4 Notifier

The [inbox controller](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/controllers/inbox.cpp) creates
`notifications` on startup. Enabling FCM also creates the [device and queue tables](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/push/queue.cpp).
The service has a separate SQLite file or PostgreSQL database. The inbox entry
and jobs for its registered devices commit in one transaction.

```mermaid
erDiagram
    notifications ||--o{ push_queue : generates
    push_devices ||--o{ push_queue : receives
    notifications {
        BIGINT id PK
        BIGINT recipient_id
        TEXT source_id
        BIGINT calendar_id
        TEXT kind
        BIGINT requester_id
        TEXT access
        BIGINT event_id
        TEXT created_at
    }
    push_devices {
        BIGINT id PK
        BIGINT user_id
        TEXT target UK
        TEXT target_type
    }
    push_queue {
        BIGINT notification_id PK,FK
        BIGINT device_id PK,FK
        INTEGER attempts
        BIGINT next_attempt
    }
```

| Table | Invariant | Read path |
| --- | --- | --- |
| `notifications` | `UNIQUE (recipient_id, source_id)` deduplicates a RUZ change per recipient. For access requests, `source_id` is null and repeated requests can produce new entries. | `notifications_inbox (recipient_id, id DESC)` serves the latest 50 rows. |
| `push_devices` | `target` is unique. An account can have multiple devices. | `devices_user (user_id)` finds the recipient's devices at insert time. |
| `push_queue` | One row per notification and device. Deleting either parent removes the job. | `push_pending (next_attempt, notification_id)` orders due jobs for dispatch. |

The diagram uses PostgreSQL ID types. SQLite uses `INTEGER PRIMARY KEY` for generated
IDs. `created_at` is UTC text. For an access request the service stores
`kind = 'access-request'`, `requester_id` and `access`. For a schedule change it
stores the operation in `kind` and the affected `event_id`. It returns these as
`event: "schedule-change"` and `change` in the [inbox response](api.md#56-inbox-and-devices).

## 6.5 Query plans and latency

### 6.5.1 What the indexes cover

The [read target](../README.md#22-non-functional-requirements) allows 250 ms at
p95 for a weekly view, including Gateway, application code and transfer. A reader
starts with `subscriptions(user_id, calendar_id)`. A notifier starts with
`calendar_id` alone, so it needs the separate `idx_subscriptions_calendar` index.
The grant check uses the two fields of the `calendar_access` primary key. Unique
profile keys serve login and the profile ID serves direct reads.

An isolated PostgreSQL 18 run used 1,000 protected calendars, 100 subscribers and
100 single-slot events per calendar. Each of `subscriptions`, `calendar_access` and
`events` had 100,000 rows. Reader 42 followed ten calendars. There were no overrides.
After `ANALYZE`, the following are single execution times from `EXPLAIN (ANALYZE, BUFFERS)`.
Planning, HTTP and response serialization are excluded.

| Query | Observed plan | Rows returned | Execution |
| --- | --- | ---: | ---: |
| Check a user's grant | Index Scan on `calendar_access_pkey` | 1 | 0.059 ms |
| List subscribers of a calendar | Bitmap Index Scan on `idx_subscriptions_calendar` | 100 | 0.171 ms |
| Filter by calendar and deadline | Bitmap Index Scan on `idx_events_calendar` | 10 | 0.049 ms |
| Read IDs for a Moscow week | Indexed subscription, access and calendar lookups, then JSON filtering | 70 | 3.896 ms |

The weekly query retains the [handler's](../services/calendars/controllers/calendar_events.cpp)
access and slot predicates but only selects IDs and omits sorting. PostgreSQL scanned
the small calendar table and empty overrides table, then examined 1,000 candidate
schedules and discarded 930. It used the calendar prefix of the unique event index.
The deadline index cannot answer a slot intersection inside JSON. The plan supports
the latency budget at this sample size. It cannot establish p95 under concurrency.

For this fixture, `pg_total_relation_size('events')` was 27,377,664 bytes including
indexes, about 274 bytes per row. The [six-year estimate](../README.md#33-persistent-storage)
uses a larger allowance for real source metadata. Recheck it using imported lessons
with multiple slots and personal overrides before allocating production storage.

### 6.5.2 How to reproduce the measurements

Run the following only in an empty disposable database initialized with the
[PostgreSQL schema](../services/calendars/sql/001_schema.sql). The fixture assumes
the first generated calendar ID is 1. Database versions, caches and hardware
affect both timings and plan choice.

<details>
<summary>SQL fixture and four measured queries</summary>

```sql
INSERT INTO calendar_types (id, description) VALUES ('manual', 'Manual');
INSERT INTO calendars (type_id, external_id, owner_id, visibility)
SELECT 'manual', n::text, 1, 'protected' FROM generate_series(1,1000) n;

INSERT INTO calendar_access (calendar_id, user_id, access)
SELECT c, 2 + (c - 1) % 100 * 100 + u, 'r'
FROM generate_series(1,1000) c CROSS JOIN generate_series(0,99) u;
INSERT INTO subscriptions (calendar_id, user_id)
SELECT calendar_id, user_id FROM calendar_access;

SET TIME ZONE 'UTC';
INSERT INTO events (calendar_id, name, global_scheduled, finish_before)
SELECT c, 'Lesson ' || n,
       jsonb_build_array(jsonb_build_object('start', t, 'end', t + interval '1 hour')),
       t + interval '1 hour'
FROM generate_series(1,1000) c
CROSS JOIN generate_series(0,99) n
CROSS JOIN LATERAL (SELECT timestamptz '2026-01-01 07:00Z' + n * interval '1 day' AS t) d;
ANALYZE;

EXPLAIN (ANALYZE, BUFFERS)
SELECT access FROM calendar_access WHERE calendar_id = 1 AND user_id = 42;

EXPLAIN (ANALYZE, BUFFERS)
SELECT user_id FROM subscriptions WHERE calendar_id = 1;

EXPLAIN (ANALYZE, BUFFERS)
SELECT id FROM events WHERE calendar_id = 1 AND finish_before > '2026-04-01';

EXPLAIN (ANALYZE, BUFFERS)
SELECT e.id
FROM subscriptions s
JOIN calendars c ON c.id = s.calendar_id
JOIN events e ON e.calendar_id = c.id
LEFT JOIN event_overrides o ON o.event_id = e.id AND o.user_id = s.user_id
WHERE s.user_id = 42
  AND (c.visibility = 'public' OR c.owner_id = s.user_id OR
       (c.visibility = 'protected' AND EXISTS (
           SELECT 1 FROM calendar_access a
           WHERE a.calendar_id = c.id AND a.user_id = s.user_id)))
  AND EXISTS (
      SELECT 1 FROM jsonb_array_elements(COALESCE(o.local_scheduled, e.global_scheduled)) slot
      WHERE (slot->>'start')::timestamptz < '2026-01-08 00:00+03'
        AND (slot->>'end')::timestamptz >= '2026-01-01 00:00+03');

SELECT pg_total_relation_size('events'), pg_relation_size('events'), count(*) FROM events;
```

</details>

For SQLite, enable foreign keys on each connection. Check the first three predicates
with `EXPLAIN QUERY PLAN`. The primary key and both named secondary indexes support
the same access patterns. Run the date filter against `json_each` on SQLite. PostgreSQL
uses `jsonb_array_elements`.

### 6.5.3 When the workload grows

Repeat the weekly read with six years of history and concurrent writers. Compare
candidate rows, buffer reads, query time, lock waits and [end-to-end p95](verification.md).
If JSON expansion dominates, store searchable slots with calendar, event, start,
end and optional account ID, keeping overrides consistent in the write transaction.
Index the calendar and time columns and recheck the midnight boundary, multi-slot
events, access revocation and empty overrides. Benchmark the change against the same
dataset before adopting it.
