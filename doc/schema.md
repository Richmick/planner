# User and event storage

Users owns [users.sqlite](../services/users/users.sqlite). Calendars uses
[PostgreSQL 18+](../services/calendars/sql/001_schema.sql) or
[SQLite](../services/calendars/sql/001_schema.sqlite.sql). IDs cross service
boundaries through the [API](api.md). Calendars stores profile IDs without a
foreign key to the Users database.

## Relationships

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

## Users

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

## Calendars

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

### Shared events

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

### Personal event overrides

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

### Changes from RUZ

Inserting or deleting a RUZ event with an external ID writes an outbox entry.
Updates do so when `name`, `global_scheduled`, `source_data` or `finish_before`
changes. The payload retains the event ID after deletion. The outbox and the
event change commit together. The relay uses the calendar ID to find
subscribers via `idx_subscriptions_calendar` and checks their current access.
