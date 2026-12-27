# Planner HTTP API

Use the [Gateway](../services/gateway/plugins/proxying.cpp) over HTTPS. Send
`Content-Type: application/json` for requests with a JSON body. Preserve cookies
between calls. After login, Gateway reads the profile from the `PLANNER-SESSID`
session and supplies `user-id` and `user-name` to the service.

The tables below cover the handlers built by this branch. See
[Notifier extensions](#notifier-extensions) for the additional routes and event
fields in `v0.2.1-notifier`. See the [database schema](schema.md) for storage.

## Accounts

| Method and path | Request | Success |
| --- | --- | --- |
| `POST /api/auth/logup` | `nickname`, `email` and `password` (at least 8 bytes) | 204, sign in separately |
| `POST /api/login` | `nickname`, `password` and optional `remember_me` (defaults to true) | 200, `id`, `nickname` and optional `refresh` |
| `POST /api/login` | `{"refresh":"<saved value>"}` with the matching signature cookie | 200, `id` and optional replacement `refresh` |
| `GET /api/users/{id}` | Numeric profile ID | 200, `nickname` and `email`, or 404 if missing |
| `POST /api/logout` | No body | 204, Gateway clears the session |

Registration and login are public. Logout clears the current session even if
there is no profile. Other application routes require a signed-in user (401).
An unavailable session can produce 419. Invalid input, a duplicate email or
nickname, bad credentials and invalid refresh data produce 400.

For example, after registration send `POST /api/login` with

```json
{"nickname":"student","password":"example-password","remember_me":false}
```

A successful password login can return `{"id":42,"nickname":"student"}`.
When refresh is configured, keep both the JSON value and the HTTP-only
signature cookie. Replace both when the [Users service](../services/users/controllers/profiles.cpp)
issues a new pair.

## Sources and subscriptions

| Method and path | Request | Success |
| --- | --- | --- |
| `GET /api/calendars/sources` | No body | 200, array of `type_id` and `description` objects |
| `POST /api/calendars/sources` | `{"type_id":"manual","description":"Personal"}` | 201, inserted or updated source type |
| `GET /api/calendars/calendars` | No body | 200, array of subscriptions the caller can still read |
| `POST /api/calendars/calendars` | `{"name":"5130904/40101"}` for RUZ, or the example below | 201, `calendar_id`, `source_type`, `external_id` and `name` |
| `GET /api/calendars/calendars/{id}` | Positive calendar ID | 200, one calendar |

Source type IDs match `[A-Za-z0-9_-]{1,7}`. The default type is `ruz`.
The server resolves the group name through RUZ (404 if absent, 502 on an
upstream failure). For another registered source, supply a nonempty external
ID up to 255 characters.

```json
{"source_type":"manual","external_id":"team-17","name":"Study group"}
```

Repeating a subscription to the same accessible source and external ID
returns the existing calendar ID. The subscription remains unique. A calendar
read returns the following shape.

```json
{
  "calendar_id":17,
  "source_type":"manual",
  "external_id":"team-17",
  "metadata":{"name":"Study group"},
  "created_at":"2026-10-24T08:00:00Z",
  "visibility":"public"
}
```

## Access requests and grants

Use `POST /api/notifier/events` to request access and
`POST /api/calendars/calendars/{id}/access` to grant it.

Signed-in users can read public calendars. A private calendar returns 404 to
everyone except its owner. A protected calendar returns 403 to a caller without
a grant. The levels are `r` (read), `w` (write) and `s` (supervise). Ownership
comes from `owner_id`. Sending `owner` as a grant returns 400.

1. User 42 opens protected calendar 17 and receives 403.
2. The user sends `POST /api/notifier/events` with the following body.

```json
{"calendar_id":17,"user_id":42,"event":"access-request","access":"r"}
```

Gateway routes this POST to [Calendars](../services/calendars/controllers/calendar_access.cpp).
A different requester's ID produces 403. Sufficient existing access produces
409. A successful upstream acknowledgement produces 202 and leaves permissions
unchanged. An empty `custom_config.notifier.address` (the default here) produces
421. A failed upstream request produces 502, a timeout 504.

3. The owner or a supervisor sends `POST /api/calendars/calendars/17/access`
   with `{"user_id":42,"access":"r"}`. The service updates the grant and
   subscribes the reader in one transaction. Success returns 204.
4. The reader repeats `GET /api/calendars/calendars/17` and receives 200.

## Events and scheduling

| Method and path | Request | Success |
| --- | --- | --- |
| `GET /api/calendars/events?from=2026-10-24&to=2026-10-30` | Both dates required, `YYYY-MM-DD` | 200, events with a slot in the requested period |
| `GET /api/calendars/events/active` | No body | 200, unfinished events with a nonempty schedule on this branch |
| `POST /api/scheduler/calculate` | `[{"id":13},{"id":91}]` | 200, array of objects containing the submitted IDs |

Both [event queries](../services/calendars/controllers/calendar_events.cpp)
filter by subscription and current read permission. A personal override takes
precedence over the shared event. Range queries include finished events. Dates
use `Europe/Moscow` and include the final day. The SQL test is
`slot.start < midnight_after_to` and `slot.end >= midnight_from`. The aliases `date_from`
and `date_to` are accepted. Invalid or reversed dates return 400.

```json
[
  {
    "event_id":13,
    "calendar_id":17,
    "source_type":"manual",
    "name":"Seminar",
    "scheduled":[{"start":"2026-10-24T07:00:00Z","end":"2026-10-24T08:00:00Z"}],
    "confirmed":null,
    "finished":false,
    "success":false,
    "dependencies":null,
    "restrictions":null,
    "overlap":"inclusive",
    "interruptible":true,
    "version":1
  }
]
```

[Scheduler](../services/scheduler/controllers/tasks.cpp) expects an array
with an integer `id` per item. A missing ID or a non-array request returns
400. The current handler returns IDs without calculated time slots.

## Notifier extensions

These changes are present in [v0.2.1-notifier](https://github.com/Richmick/planner/tree/2043bd0/services/notifier).
In this version, the active event list also includes unscheduled tasks.
Events expose `can_delete` and, when set, `start_after` and `finish_before`.

| Method and path | Request | Success |
| --- | --- | --- |
| `DELETE /api/calendars/events/{id}` | Owner, writer or supervisor | 204 on deletion, 403 for a reader, 404 for a hidden or missing event |
| `GET /api/notifier/events` | No body | 200, up to 50 newest notifications for this account, newest first |
| `GET /api/notifier/config` | No body | 200, public Firebase settings or `{}` when disabled |
| `PUT /api/notifier/devices` | One of `{"fid":"<installation ID>"}` or `{"token":"<registration token>"}` | 204, or 409 if another account owns the registration |
| `DELETE /api/notifier/devices` | Same body as PUT | 204, removes the caller's registration if present |

Both device operations return 503 when push is disabled. The inbox still works.
Each notification includes `id`, `calendar_id`, `created_at` and `event`.
An `access-request` adds `user_id` and `access`. A `schedule-change` adds
`event_id` and `change` (`insert`, `update` or `delete`).

Internally, Calendars supplies `recipient-id` on the forwarded access request.
It uses `POST /api/notify` for schedule changes with `recipient-id` and
`idempotency-key` (outbox ID). A typical internal body is
`{"calendar_type":"ruz","calendar_id":17,"event_id":13,"change":"update"}`.
This route is unavailable through Gateway. A 202 acknowledges storage, before
any push attempt.

## Service probes

Direct `GET /api/users/status` and `GET /api/scheduler/status` return 200
with the current UTC time. The Notifier branch also provides
`GET /api/notifier/status`. These probes test service availability without
contacting Firebase.
