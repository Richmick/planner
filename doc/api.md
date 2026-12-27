# 5 HTTP API

[Project report](../README.md#5-http-api) · [Data model](schema.md) · [Latency targets](../README.md#22-non-functional-requirements)

[5.1 Conventions](#51-conventions) · [5.2 Accounts](#52-accounts) · [5.3 Calendars](#53-sources-and-calendars) · [5.4 Access](#54-access-control) · [5.5 Events](#55-events-and-scheduling) · [5.6 Notifier](#56-inbox-and-devices) · [5.7 Internal calls](#57-service-integrations) · [5.8 Pages and probes](#58-pages-and-service-probes) · [5.9 Other routes](#59-options-and-test-routes) · [5.10 PATCH draft](#510-proposed-event-patch)

## 5.1 Conventions

**Base** means the five services in this [CMake build](../CMakeLists.txt).
**Feature** refers to [8e9b314](https://github.com/Richmick/planner/tree/8e9b314c6662201005c8fb638545bf44edde071c). **Notifier** refers to
[9ad1a9a](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c), which includes Feature. A later label marks where
a route first appears. Sections 5.2–5.6 cover 19 client JSON operations.
Sections 5.7–5.9 distinguish internal calls, pages, probes, preflight registrations
and test routes. Section 5.10 is a design proposal.

### 5.1.1 Request and identity

- Use HTTPS at Gateway, normally `https://localhost`. Send JSON bodies with `Content-Type: application/json`. GET requests have no body. A 204 response has no body.
- Preserve `PLANNER-SESSID` between requests. Registration and login are public. Logout clears the current session even when no user is signed in. All other client API calls in sections 5.2–5.6 require a signed-in user.
- [Gateway](../services/gateway/plugins/proxying.cpp) replaces client identity headers with `user-id` and `user-name` derived from the session. A `user_id` in a grant identifies the recipient. The grantor comes from the session.
- Use positive integer IDs. Calendars also parses decimal strings for request and grant IDs. All p95 values below are per-operation **targets** under the [section 3 workload](../README.md#3-capacity-estimates). They are independent of HTTP timeouts.

### 5.1.2 Common responses

| Status | Meaning and client action |
| --- | --- |
| 400 | Correct invalid fields, dates, credentials or unsupported values. |
| 401 | Sign in or renew the session. Do not replay a pending write under a different account. |
| 403 | The caller lacks the relevant permission. A protected calendar can offer an access request. |
| 404 | Unknown route, missing resource or hidden private calendar. |
| 409 | The requester already has sufficient access or a device belongs to another account. Repeating an authorized grant still returns 204. |
| 419 | Gateway could not obtain a session. Re-establish it before retrying. |
| 421 | The service or forwarding address is disabled. Check configuration. |
| 429 | If rate limited upstream, respect `Retry-After`. The Feature client retries a GET once and leaves writes to the user. |
| 500 / 502 / 503 / 504 | Internal failure, failed upstream call, disabled push or timeout. After an uncertain write, check state before repeating it. |

Check the HTTP status first. Some errors use a short string such as
`{"error":"Access forbidden"}`. A validation error can instead contain a code and message.

```json
{"error":{"code":"INVALID_DATES","msg":"Supply dates in YYYY-MM-DD format with from on or before to"}}
```

## 5.2 Accounts

[Profile handlers](../services/users/controllers/profiles.cpp) · [Session and input rules](../services/users/controllers/profile_tools.cpp)

### 5.2.1 `POST /api/auth/logup`

**Public · p95 ≤ 1 s.** Supply nonempty strings. Password length is checked in
bytes, with a minimum of eight. Each email and nickname must be unique.

```json
{"nickname":"student","email":"student@example.test","password":"example-password"}
```

**204** creates the profile. Log in separately. **400** covers missing fields,
short or unsupported passwords, `NICKNAME_BUSY` and `EMAIL_BUSY`.

### 5.2.2 `POST /api/login`

**Public · p95 ≤ 1 s by password, ≤ 500 ms by refresh.** Send either form below.

| Mode | Request | Example 200 response |
| --- | --- | --- |
| Password | `{"nickname":"student","password":"example-password","remember_me":false}` | `{"id":42,"nickname":"student"}` |
| Refresh | `{"refresh":"<saved header and payload>"}` with the matching signature cookie | `{"id":42,"refresh":"<replacement>"}` |

`remember_me` defaults to true. When refresh is available, a password response can
also include `refresh`. Preserve the HTTP-only `PLANNER-JWT-SIG` cookie and replace
both parts on renewal. A nonempty `refresh` selects renewal and takes precedence over
credentials. New tokens depend on signing keys and Redis. Bad credentials or a malformed
token return **400**. Base returns 400 for expiration. The [versioned token implementation](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/users/controllers/profile_tools.cpp)
returns **401** for an expired or cancelled token.

### 5.2.3 `POST /api/logout`

**Current session · p95 ≤ 500 ms.** Send no body. Gateway clears the session and
returns **204**. A subsequent protected GET without a new login returns 401.

### 5.2.4 `GET /api/users/{id}`

**Signed in · p95 ≤ 250 ms.** `GET /api/users/42` returns **200** with
`{"nickname":"student","email":"student@example.test"}`. A missing profile
returns **404**. The response omits the password hash.

## 5.3 Sources and calendars

[Source types](../services/calendars/controllers/calendar_sources.cpp) · [Calendar handlers](../services/calendars/controllers/calendars_ctrl.cpp)

### 5.3.1 `GET /api/calendars/sources`

**Signed in · p95 ≤ 250 ms.** Returns **200** with a list ordered by source ID.
An entry has the shape `{"type_id":"manual","description":"Personal"}`.

### 5.3.2 `POST /api/calendars/sources`

**Signed in · p95 ≤ 500 ms.** Send `{"type_id":"manual","description":"Personal"}`.
`type_id` must match `[A-Za-z0-9_-]{1,7}`. The optional description defaults to an
empty string and cannot contain a NUL character. **201** returns the saved object.
Reusing the ID replaces its description. An invalid type or description returns **400**.

### 5.3.3 `GET /api/calendars/calendars`

**Signed in · p95 ≤ 250 ms.** Returns **200** with a JSON array containing the
objects described in 5.3.5. Only readable subscriptions appear, newest calendar first.
An account with no visible subscriptions receives `[]`.

### 5.3.4 `POST /api/calendars/calendars`

**Signed in · p95 ≤ 500 ms locally or ≤ 3 s for RUZ.** Create or find a calendar
and subscribe the caller. Supply a nonempty `name`, also accepted as `group`.

| Source | Body | Result |
| --- | --- | --- |
| RUZ, the default | `{"name":"5130904/40101"}` | Look up the group and use its ID as the external ID. |
| Another registered source | `{"source_type":"manual","external_id":"team-17","name":"Study group"}` | Use a nonempty external ID of at most 255 characters. The creator owns a new manual calendar. |

**201** returns the resolved calendar, for example
`{"calendar_id":17,"source_type":"manual","external_id":"team-17","name":"Study group"}`.
Repeated submissions for the same source and external ID reuse the subscription.
A writer can update its name. A reader receives the saved name. Visibility defaults
to `public`. This endpoint does not accept a visibility change.

Invalid fields return **400**, insufficient access **403**, an unknown source,
unresolved group or hidden calendar **404**, and a RUZ failure **502**.

### 5.3.5 `GET /api/calendars/calendars/{id}`

**Signed in · p95 ≤ 250 ms.** A direct read does not require a subscription.
For `GET /api/calendars/calendars/17` the following is a **200** response.

```json
{
  "calendar_id": 17,
  "source_type": "manual",
  "external_id": "team-17",
  "metadata": {"name": "Study group"},
  "created_at": "2026-10-24T08:00:00.000Z",
  "visibility": "protected"
}
```

An invalid ID returns **400**. The [access rules](../services/calendars/controllers/calendar_access.cpp)
distinguish a missing grant from a hidden resource.

| Visibility | Owner | Signed-in caller without a grant | Caller with a grant |
| --- | --- | --- | --- |
| `public` | 200 | 200 | Grants do not apply |
| `private` | 200 | 404, same as a missing ID | Grants do not apply |
| `protected` | 200 | 403 | 200 |

## 5.4 Access control

Use `r` for reading, `w` for reading and writing, or `s` for both plus grant
management. Only `owner_id` establishes ownership. The string `owner` is invalid
as a requested or granted access level.

### 5.4.1 `POST /api/notifier/events`

**Signed in · p95 ≤ 1 s with a healthy receiver.** This public-facing POST runs
through Calendars. A request by user 42 for calendar 17 looks like this.

```json
{"calendar_id":17,"user_id":42,"event":"access-request","access":"r"}
```

**202** means the receiver accepted the request. Until approval, the reader still
gets 403. Repeating an unapproved request can produce another notification.

- **400** for a bad event, ID or level. **403** for another requester's ID or a non-protected calendar unless hidden. **404** for missing or hidden calendars.
- **409** if the requester owns the calendar or already has sufficient access.
- **421** if `custom_config.notifier.address` is empty, the Base default. **502** for a failed send or rejected upstream response. **504** for an upstream timeout. The [forwarder](../services/calendars/controllers/calendar_notifications.cpp) waits up to five seconds.

### 5.4.2 `POST /api/calendars/calendars/{id}/access`

**Owner or supervisor · p95 ≤ 500 ms.** Send `{"user_id":42,"access":"r"}` to
`/api/calendars/calendars/17/access`. The operation inserts or replaces the grant
and ensures the subscription exists in the same transaction. **204** means the
reader can now retrieve calendar 17. Repeating the same grant leaves one row.
A pending request is not required.

Invalid fields return **400**. A non-manager or an ineligible visibility returns
**403**. Hidden or missing calendars return **404**.

## 5.5 Events and scheduling

### 5.5.1 `GET /api/calendars/events`

**Signed in · p95 ≤ 250 ms for one week.** Example request
`GET /api/calendars/events?from=2026-10-24&to=2026-10-30`.
Both dates are required in `YYYY-MM-DD` form. The aliases `date_from` and
`date_to` are accepted. Missing, invalid or reversed dates return **400**.

The [range handler](../services/calendars/controllers/calendar_events.cpp)
uses Moscow time and includes the final calendar day. A slot qualifies when
its start precedes midnight after `to` and its end is at or after midnight on
`from`. An event ending exactly at the lower boundary therefore qualifies.
The response includes finished events and excludes empty schedules.

**200** returns an array ordered by first scheduled start and event ID.
Personal overrides take precedence over shared values. A Base example follows.

```json
[
  {
    "event_id": 13,
    "calendar_id": 17,
    "source_type": "manual",
    "name": "Seminar",
    "scheduled": [{"start":"2026-10-24T07:00:00Z","end":"2026-10-24T08:00:00Z"}],
    "confirmed": null,
    "finished": false,
    "success": false,
    "dependencies": null,
    "restrictions": null,
    "overlap": "inclusive",
    "interruptible": true,
    "version": 1
  }
]
```

### 5.5.2 `GET /api/calendars/events/active`

**Signed in · p95 ≤ 250 ms.** No parameters. Both event lists require a readable
subscription. **200** returns unfinished events in the shape shown above. Base
excludes empty schedules. Feature includes unscheduled pool tasks with
`"scheduled":[]`, adds `can_delete` to both lists and returns `start_after` and
`finish_before` as UTC timestamps when set. Neither list currently has pagination.

### 5.5.3 `DELETE /api/calendars/events/{id}`

**Feature · owner, writer or supervisor · p95 ≤ 500 ms.** Send
`DELETE /api/calendars/events/13` with no body. This deletes the shared event
and cascades to its overrides. **204** means deletion succeeded. A reader without
write access gets **403**. An invalid, hidden, previously deleted or unknown event
returns **404**. Repeating a successful deletion leaves the event absent.
Use [the corrected PostgreSQL query](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/calendars/controllers/calendar_events.cpp)
in Notifier for the PostgreSQL case.

### 5.5.4 `POST /api/scheduler/calculate`

**Signed in · p95 ≤ 500 ms for ten items.** Send a nonempty JSON array, for
example `[{"id":13},{"id":91}]`. The [current handler](../services/scheduler/controllers/tasks.cpp)
returns **200** with `[{"id":13},{"id":91}]`. It validates IDs without assigning
time slots. Malformed JSON, a non-array body, a missing ID or an incompatible field
type can return **400**. Avoid an empty array because the current serializer emits
a lone closing bracket for that input.

## 5.6 Inbox and devices

These four client operations require the Notifier snapshot. See the [inbox](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/controllers/inbox.cpp)
and [device handlers](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/controllers/devices.cpp). A disabled
push channel leaves the inbox available.

### 5.6.1 `GET /api/notifier/events`

**Signed in · p95 ≤ 250 ms.** No parameters. **200** returns at most 50 entries for
the caller in descending ID order. The server sends `Cache-Control: no-store`.
The inbox distinguishes a requester's ID from an affected event's ID.

```json
[
  {"id":8,"created_at":"2026-10-24T08:02:00Z","calendar_id":17,"event":"access-request","user_id":42,"access":"r"},
  {"id":7,"created_at":"2026-10-24T08:01:00Z","calendar_id":19,"event":"schedule-change","event_id":13,"change":"update"}
]
```

`change` is `insert`, `update` or `delete`. Read current details through Calendars
so a revoked grant takes effect even when an older inbox entry is still visible.

### 5.6.2 `GET /api/notifier/config`

**Signed in · p95 ≤ 250 ms.** No parameters. **200** returns `{}` when disabled.
Otherwise the object contains the public strings `projectId`, `appId`, `apiKey`,
`messagingSenderId` and `vapidKey` with `Cache-Control: no-store`. The browser
needs all five nonempty fields to offer registration.

### 5.6.3 `PUT /api/notifier/devices`

**Signed in · push enabled · p95 ≤ 500 ms.** Provide exactly one of the following.

| Body | Validation |
| --- | --- |
| `{"fid":"c123456789012345678901"}` | Exactly 22 letters, digits, underscores or hyphens |
| `{"token":"example-device-token"}` | 1–2,048 characters from the same set plus `:.=` |

**204** registers the installation for the caller. Repeating the same registration
is safe. **400** rejects malformed targets, **409** indicates a different owner and
**503** means push is disabled.

### 5.6.4 `DELETE /api/notifier/devices`

**Signed in · push enabled · p95 ≤ 500 ms.** Send the same JSON body as PUT,
for example `{"fid":"c123456789012345678901"}`. **204** removes the caller's
registration if it exists. Pending sends to that installation cascade on removal.
Another user's registration is unaffected. Repeating the request returns 204.
**400** and **503** have the same meanings as for PUT.

## 5.7 Service integrations

### 5.7.1 Calendars to Notifier

These calls stay inside the service network. Clients must use Gateway.
Base has a [generic outbox receiver](../services/calendars/outbox/outbox_relay.cpp)
configured by URL. It receives `POST` with `{"id":"<outbox UUID>","payload":{"calendar_id":19,"event_id":13,"change":"update"}}`.
A 2xx acknowledgement removes the row. When no URL is configured the row stays pending.
The separate Base access forwarder sends the four fields in 5.4.1 to its configured
receiver. The Notifier snapshot adds the recipient protocol below.

| Internal route | Caller and input | Result |
| --- | --- | --- |
| `POST /api/notifier/events` | Calendars supplies the owner's `recipient-id` and the checked body from 5.4.1. | 202 after storage. This is the second hop of the public request. |
| `POST /api/notify` | The relay supplies `recipient-id` for each eligible subscriber, `idempotency-key` of 1–64 characters and the change body below. | 202 for a stored or already recorded change. Gateway does not expose this path. |

```json
{"calendar_type":"ruz","calendar_id":19,"event_id":13,"change":"update"}
```

Both handlers reject missing or invalid recipient headers or a forwarded `user-id`
with **403**, malformed payloads with **400** and storage errors with **500**.
The inbox and any per-device jobs commit together. The key on recipient and source
deduplicates change retries. Target p95 is 500 ms per internal write. A queued
push is distinct from a device acknowledgement.

### 5.7.2 Outbound dependencies

| Caller | Remote endpoint | Input and expected result |
| --- | --- | --- |
| [Calendars](../services/calendars/scheduler/ruz_client.cpp) | `GET https://ruz.spbstu.ru/api/v1/ruz/search/groups?q={name}` | URL-encoded group name. The response supplies a `groups` array from which Calendars resolves the ID. |
| Calendars | `GET https://ruz.spbstu.ru/api/v1/ruz/scheduler/{group_id}?date=YYYY-MM-DD` | Week date and group ID. The importer parses the returned timetable and writes changed lessons. |
| [Notifier OAuth](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/push/oauth.cpp) | `POST https://oauth2.googleapis.com/token` | Form-encoded signed service account assertion. A 200 response supplies `access_token` and `expires_in`. |
| [Notifier push](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/push/fcm.cpp) | `POST https://fcm.googleapis.com/v1/projects/{project_id}/messages:send` | Bearer authorization and a JSON `message` with a target and notification ID. HTTP 200 confirms acceptance by FCM. |

The sender renews credentials once after 401. It drops a rejected 400 message,
removes a device on 404 with `UNREGISTERED`, and delays retries on 429 by at least
60 seconds. Temporary errors have a limit of eight queue attempts. Neither the
credential file nor a bearer token belongs in a browser request.

## 5.8 Pages and service probes

### 5.8.1 Frontend

[Page handlers](../services/frontend/controllers/account.cpp) use GET without a
request body and return HTML. Loading the page does not authorize access to its data.

| Method and path | Response |
| --- | --- |
| `GET /` | 200, home page |
| `GET /login` | 200, sign-in form |
| `GET /register` | 200, registration form |
| `GET /calendar` | 200, calendar page |
| `GET /admin/load-test-pannel` | 200, [local test panel](../services/frontend/controllers/admin.cpp). The spelling matches the registered route. |

Frontend also serves the static asset tree. In Notifier this includes
`GET /firebase-messaging-sw.js` for the browser service worker. Page and asset
requests are separate from the JSON API timing targets.

### 5.8.2 Health checks

The [health plugin](../common/health_check.cpp) responds directly on the service
listener. Gateway still checks sessions for proxied calls. Probes return **200**
and UTC time as text. With `?load=1` the handler returns `time`, `cpu`, `mem`
and `avail-mem` as JSON. The resource fields currently contain zero placeholders.

| Method and path | Default direct address | Scope |
| --- | --- | --- |
| `GET /api/users/status` | `127.0.0.1:5701` | Base |
| `GET /api/scheduler/status` | `127.0.0.1:5703` | Base |
| `GET /api/notifier/status` | `127.0.0.1:5704` | Notifier, independent of FCM connectivity |

## 5.9 OPTIONS and test routes

### 5.9.1 OPTIONS registrations

The following service handlers explicitly list `OPTIONS`. This list describes
route registrations. Gateway only forwards POST on its login and logout paths.
An OPTIONS registration does not grant an application permission.

| Service | Registered method and path |
| --- | --- |
| Users | `OPTIONS /api/auth/logup`, `OPTIONS /api/login`, `OPTIONS /api/users/{id}` |
| Calendars | `OPTIONS /api/calendars/sources`, `OPTIONS /api/calendars/calendars`, `OPTIONS /api/calendars/events`, `OPTIONS /api/calendars/events/active` |
| Test monitor | `OPTIONS /api/load-test/start`, `OPTIONS /api/load-test/stop`, `OPTIONS /api/load-test/logs/{service}` |

### 5.9.2 Local test monitor

The [test controller](../tests/load-test/loader/controllers/monitor.cpp) belongs
to a separate executable outside the application Gateway. Its
[default listener](../config/load-test.json) is loopback only. These endpoints
are excluded from the user workload and latency objectives.

| Route | Request and response |
| --- | --- |
| `POST /api/load-test/start` | No body. Requests the configured test run, 204. |
| `POST /api/load-test/stop` | No body. Requests a stop, 204. |
| `GET /api/load-test/logs/{service}` | Latest text log for `gateway`, `gateway-access`, `users` or `users-access`. Unknown service returns 404, unavailable file 500. |
| `WS /api/load-test/status` | WebSocket upgrade on GET. The monitor broadcasts status to connected listeners. |

### 5.9.3 Inactive declarations

The [Calendars build](../services/calendars/CMakeLists.txt) excludes the legacy
[events](../services/calendars/controllers/events_ctrl.h) and
[sources](../services/calendars/controllers/sources_ctrl.h) controllers.
Their collection GET/POST, item GET/PUT/DELETE and OPTIONS declarations under
`/api/events` and `/api/sources`, including `POST /api/sources/renew-subscribes/{user-id}`,
are not application routes. User PUT, DELETE and subscribe declarations are commented
out. There is no generic calendar DELETE, event POST or event-by-ID GET in the
current Calendars router. Use the date and active lists for reads.

## 5.10 Proposed event PATCH

**Design only.** None of the three snapshots registers `PATCH`. The following
contract describes how the shared event editor could work. Existing clients
keep personal duration and placement changes locally.

### 5.10.1 `PATCH /api/calendars/events/{id}`

**Proposed authorization** — calendar owner, writer or supervisor, with the
same check as event deletion. **Proposed p95** — 500 ms for a local write.

Send the event's current integer `version` and at least one editable field.
Omitted fields stay unchanged. A nonempty `name` replaces the title, `finished`
is a boolean, and the two time bounds take UTC timestamps or `null` to clear a
bound. Do not change the event ID, calendar ID, source identity or another user's override.

```json
{"version":3,"name":"Review notes","start_after":"2026-10-24T09:00:00Z","finish_before":"2026-10-24T11:00:00Z"}
```

The proposed server would check access and version in the write transaction,
reject an inverted time window and increment the version once. For event 13 a
successful response would be **200** with `{"event_id":13,"version":4}`.
Invalid input would return **400**, an anonymous request **401**, insufficient
write access **403**, a missing or hidden event **404**, and a stale version
**409**. After a conflict the client would reload the event list before retrying.
