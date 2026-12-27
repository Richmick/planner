# Planner

Planner combines the SPbPU timetable with personal tasks. Students can subscribe to
a group calendar, share access and move tasks around fixed classes in a day or week view.

**Course project · Software Construction · Peter the Great St. Petersburg Polytechnic University**

| Team member | Academic group | GitHub |
| --- | --- | --- |
| Гусейнов Гусейн Али оглы | 5130904/40101 | [GuseynovGuseynGG](https://github.com/GuseynovGuseynGG) |
| Рычков Михаил Константинович | 5130904/40101 | [Richmick](https://github.com/Richmick) |

[1 Problem](#1-problem) · [2 Requirements](#2-requirements) · [3 Capacity](#3-capacity-estimates) · [4 Architecture](#4-architecture) · [5 API](#5-http-api) · [6 Database](#6-database-design) · [7 Scaling](#7-scaling-to-ten-times-the-load) · [8 Development](#8-implementation-and-debugging) · [9 Testing](#9-testing) · [10 Build](#10-build-and-run)

**Version scope.** This report covers three snapshots of v0.2.1. The labels below
also appear in the API reference and diagrams.

| Label | Source | What can be run |
| --- | --- | --- |
| Base | [Release code at f758da7](https://github.com/Richmick/planner/tree/f758da763ec4b23d88535aa27695395f30166214) in this documentation checkout | Gateway, Frontend, Users, Calendars and Scheduler. Calendars can forward requests to a configured receiver. |
| Feature | [8e9b314](https://github.com/Richmick/planner/tree/8e9b314c6662201005c8fb638545bf44edde071c) | Adds task distribution, event deletion, session recovery and automated tests. |
| Notifier | [9ad1a9a](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c) | Includes Feature, the PostgreSQL deletion fix, a personal inbox and optional Firebase delivery. This is the six-service build tested in section 9. |

## 1 Problem

A change to the university timetable can invalidate several personal commitments at once.
Students have to check the timetable repeatedly and find new time slots without missing
deadlines or moving fixed appointments. In a shared calendar, they may also miss a
change made by somebody else.

## 2 Requirements

### 2.1 User stories and acceptance criteria

| ID | User story | Observable result |
| --- | --- | --- |
| US1 | When a class moves, I want to rearrange only the affected part of my day so my other commitments stay put. | In Feature, redistribute a selected interval. Fixed events and events crossing the selection boundary keep their times. |
| US2 | When my tasks exceed the available time, I want to see what still needs a slot so I can decide what to defer. | In Feature, each scheduled task fits completely between its earliest start and latest finish. Tasks that do not fit remain in the pool. |
| US3 | When a class changes, I want to see the change before deciding whether to revise my plan. | With Notifier, a current subscriber with read access gets a single inbox entry for a retried change. No automatic personal rescheduling occurs. |
| US4 | When I join a study group, I want to request access to its protected calendar so I can follow it after approval. | The reader gets 403, submits a request, still gets 403, then receives 200 after a grant. A private calendar stays hidden behind 404. |

### 2.2 Non-functional requirements

These are design and acceptance targets for the six-service configuration. Section 9
reports what has been measured. The [API reference](doc/api.md) assigns a latency
budget to each operation.

| ID | Indicator | Target and scope |
| --- | --- | --- |
| NFR1 | Throughput | 50,000 daily active users, 200,000 sessions/day and 494 HTTP requests/s for a 30-minute peak with the mix in section 3. |
| NFR2 | Read latency | p95 ≤ 250 ms per route for profiles, subscriptions, a one-week calendar, active tasks and the latest 50 notifications. |
| NFR3 | Local operations | p95 ≤ 500 ms per route for local writes, session refresh, logout, device registration and a 10-item Scheduler request. |
| NFR4 | Password operations | p95 ≤ 1 s for registration and password login, including password hashing or verification. |
| NFR5 | External dependencies | p95 ≤ 3 s for a RUZ group subscription with a healthy upstream. A request for access should reach the inbox and return 202 within 1 s at p95. |
| NFR6 | Change propagation | With healthy services, p95 ≤ 6 minutes from a committed RUZ change to a visible inbox entry in an active tab. The relay checks every 5 minutes and the tab polls every 15 seconds. |
| NFR7 | Reliability and privacy | At least 99.9% of valid in-scope requests return their expected status during the peak test. Zero unauthorized reads, unauthorized mutations or duplicate inbox entries for the same recipient and outbox ID in the failure suite. |
| NFR8 | Data retention | Size persistent storage for six years of history at the creation rates in section 3. Explicit deletion still applies. Archival and automatic expiry remain future work. |

Measure elapsed time at the client from sending the request to receiving the last byte
through Gateway. Report the 95th percentile per operation, with timeouts counted as
failures. Use the expected outcomes of valid test cases as the reliability denominator,
including intentional 403 and 404 checks. Report connection failures, timeouts, 5xx and
unexpected statuses separately. The RUZ polling interval before detection and delivery
from FCM to an offline device fall outside NFR6.

## 3 Capacity estimates

### 3.1 Workload and read/write ratio

Assume 50,000 active users, four three-minute sessions each, spread across 18 active
hours (64,800 s). The 5,000 daily password logins and registrations are included in
the 200,000 sessions. Most other sessions reuse credentials. At 3.09 session starts/s,
about **556 sessions** overlap on average. A fivefold peak models the breaks between classes.

One session reads 20 event objects and changes six. That gives **20:6 ≈ 3.33 reads
per write**, or 4 million reads and 1.2 million changes per day. Edits and deletions
count as changes. For storage, assume ten new events per person per week, about
71,429 new rows per day before deduplication.

### 3.2 Request volume and traffic

The sizing model allows for server-side saves and calculations even when the current UI
does the work locally. A single event-list response can carry all 20 objects. The HTTP
count therefore differs from the object read/write ratio.

| Component | Requests/session | KiB/session | Assumption |
| --- | ---: | ---: | --- |
| Connection setup | 0 | 7.0 | One TCP/TLS handshake, connection reused |
| HTML, JS and CSS | 10 | 29.0 | 10 KiB page + 90 KiB assets × 20% cache misses × 0.5 compression + 10 KiB headers |
| Session check or login | 1 | 1.0 | Typical small exchange |
| Event list | 1 | 4.0 | 20 × 300 bytes × 0.5 plus 1 KiB headers |
| Changes | 6 | 7.2 | Six 1.2 KiB exchanges |
| Scheduling | 2 | 6.0 | Two 3 KiB exchanges for ten items each |
| Inbox | 12 | 24.0 | One 2 KiB exchange every 15 s in a visible tab |
| **Total** | **32** | **78.2** | **Both directions at the client boundary** |

- **Requests** — 200,000 × 32 = 6.4 million/day. Dividing by 64,800 gives 98.77 requests/s on average and about 494 requests/s at peak.
- **Traffic** — 200,000 × 78.2 KiB = 14.92 GiB/day, or 241 KiB/s during active hours and 9.89 Mbit/s at peak.
- **Sensitivity** — each extra 1 KiB in a poll adds 2.29 GiB/day. Hidden tabs pause polling. The 2 KiB assumption represents a small inbox. Test a full 50-entry response separately.

The original 52.2 KiB session estimate excluded inbox polling and two small request
overheads. Its total was 9.96 GiB/day. Internal HTTP, database replication, RUZ and
FCM traffic require separate measurements.

### 3.3 Persistent storage

Assume a stable account population, 365.25 days/year and no automatic purge during
the six-year window. Sizes are planning assumptions for payloads.

| Data | Formula | Six years |
| --- | --- | ---: |
| Profiles | 50,000 × 200 bytes | 9.54 MiB |
| Events | 50,000 × 10/7 × 365.25 × 6 × 300 bytes | 43.74 GiB |
| Notifications | One per user/day × 50,000 × 365.25 × 6 × 200 bytes | 20.41 GiB |

About 156.5 million events and 109.6 million notifications give **64.15 GiB** of
payload. Allowing twice that for rows, indexes and related tables, then adding 25%
headroom, gives **160.39 GiB per copy**, rounded up to 161 GiB. Three copies require
483 GiB at that allocation, plus backups and transaction logs. Shared classes can
reduce the event count. Large source JSON, overrides and a backlog of pending sends
can increase it. Validate the multiplier against database sizes as the dataset grows.

## 4 Architecture

### 4.1 C4 level 1 — System context

A student can be a reader on one calendar and an owner on another. The owner
may delegate access decisions to a supervisor. Planner imports the group timetable
and stores notifications even when browser push is off.

```mermaid
flowchart TB
    U(["Student<br/>Person"]) -->|Plans tasks and follows groups| P
    O(["Owner or supervisor<br/>Person"]) -->|Grants calendar access| P
    P["Planner<br/>Software system<br/>Combines timetables and personal tasks"]
    P -->|Searches groups and reads lessons| R["SPbPU RUZ<br/>External timetable system"]
    P -->|Requests an access token| A["Google OAuth 2.0<br/>External identity service"]
    P -->|Submits optional push messages| M["Firebase Cloud Messaging<br/>External delivery service"]
    M -->|Web push| U
    classDef actor fill:#16364f,color:#fff,stroke:#16364f
    classDef system fill:#006b61,color:#fff,stroke:#006b61
    class U,O actor
    class P system
```

### 4.2 C4 level 2 — Containers

The diagram shows the Notifier snapshot. Base runs five server processes.
In Compose those processes share a container and communicate over loopback.
Each C4 container below represents a running application or data store.

```mermaid
flowchart TB
    User(["Student or calendar owner"]) -->|Uses| UI
    subgraph Planner
        UI["Web application · HTML / JS<br/>Displays and rearranges tasks"]
        UI -->|HTTPS| G["Gateway · C++ / Drogon · 443<br/>Sessions and routing"]
        G -->|HTTP| F["Frontend · 5700<br/>Views and assets"]
        G -->|HTTP| U["Users · 5701<br/>Profiles and login"]
        G -->|HTTP| C["Calendars · 5702<br/>Access, events and RUZ sync"]
        G -->|HTTP| S["Scheduler · 5703<br/>Validates calculation requests"]
        G -->|HTTP| N["Notifier · 5704<br/>Inbox and push queue"]
        C -->|HTTP · requests and changes| N
        U -->|SQL| D[("Profiles<br/>SQLite")]
        U -->|Refresh state| K[("Redis")]
        C -->|SQL| E[("Calendar data<br/>PostgreSQL or SQLite")]
        N -->|SQL| I[("Inbox and devices<br/>PostgreSQL or SQLite")]
    end
    C -->|HTTPS| R["RUZ"]
    N -->|HTTPS| A["Google OAuth and FCM"]
    classDef app fill:#006b61,color:#fff,stroke:#006b61
    class G,F,U,C,S,N app
```

The server processes use C++ and Drogon. The browser keeps personal task layouts
in local storage. In Feature it places constrained tasks into the first free interval
that fits, giving priority to earlier latest-start times. Scheduler currently validates
IDs and returns them. It does not compute placements or synchronize browser layouts.

### 4.3 Authentication and calendar access

Gateway ends the HTTPS connection and obtains the profile from the session cookie.
Users checks a libsodium password hash. With refresh enabled, the browser sends the
JSON `refresh` value and an HTTP-only signature cookie to renew the session.
Gateway rebuilds the caller headers before forwarding authenticated requests.

A public calendar is readable after login. A private calendar returns 404 to anyone
other than its owner. A protected calendar returns 403 until the caller has access.
A grant and the corresponding subscription commit together. The following trace
uses the Notifier snapshot and omits Gateway for readability.

```mermaid
sequenceDiagram
    participant R as Reader
    participant C as Calendars
    participant N as Notifier
    participant O as Owner
    R->>C: GET calendar 17
    C-->>R: 403 Forbidden
    R->>C: POST access request for user 42
    C->>N: Store request for the owner
    N-->>C: 202 Accepted
    C-->>R: 202, access still pending
    O->>N: GET personal inbox
    N-->>O: Request from user 42
    O->>C: POST grant for user 42
    C-->>O: 204 No Content
    R->>C: GET calendar 17
    C-->>R: 200 OK
```

### 4.4 Timetable changes and delivery

Calendars looks up the group on `ruz.spbstu.ru`. In Base, the [RUZ scheduler](services/calendars/scheduler/ruz_scheduler.cpp)
refreshes a week of lessons at startup, at 05:00 and 18:00 Moscow time and again
for the relevant group half an hour before a lesson.

In the Notifier snapshot, the [poller](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/calendars/plugins/ruz/poller.cpp)
reads `static` and `pre_lesson` at the plugin root. The [configuration](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/config/calendars.json)
places both under `sync`. Startup sync is enabled, but these timers are skipped.
The tests inject changes in SQL. NFR6 starts when Calendars commits the change.

A changed lesson and its outbox record commit in one transaction. If RUZ fails, the
last saved data remains readable. A change leaves personal plans in place until the
user chooses to rearrange them.

Base sends the outbox envelope to a configured URL. Without one it keeps the rows.
Notifier adds a per-recipient relay, rechecks read access and deduplicates retries by
recipient and outbox ID. A lost acknowledgement can cause another send. The unique
key prevents a second inbox entry for that change. Web push uses a separate queue.
FCM acceptance alone cannot confirm that a device displayed the message.

## 5 HTTP API

The [numbered API reference](doc/api.md) covers the request body, parameters,
permissions, responses, errors and p95 target for each application route. It also
lists HTML pages, service probes, OPTIONS registrations, internal calls and the
separate test monitor.

| Client operation | Method and path | Availability |
| --- | --- | --- |
| Register, authenticate, end a session | `POST /api/auth/logup`, `POST /api/login`, `POST /api/logout` | Base |
| Read a user profile | `GET /api/users/{id}` | Base |
| List or define sources | `GET /api/calendars/sources`, `POST /api/calendars/sources` | Base |
| List subscriptions or subscribe | `GET /api/calendars/calendars`, `POST /api/calendars/calendars` | Base |
| Read a calendar | `GET /api/calendars/calendars/{id}` | Base |
| Request or grant access | `POST /api/notifier/events`, `POST /api/calendars/calendars/{id}/access` | Base, requests need a receiver |
| Read a period or unfinished events | `GET /api/calendars/events?from=2026-10-24&to=2026-10-30`, `GET /api/calendars/events/active` | Base |
| Submit event IDs | `POST /api/scheduler/calculate` | Base |
| Delete a shared event | `DELETE /api/calendars/events/{id}` | Feature, PostgreSQL fix in Notifier |
| Read the inbox and public Firebase settings | `GET /api/notifier/events`, `GET /api/notifier/config` | Notifier |
| Register or remove a device | `PUT /api/notifier/devices`, `DELETE /api/notifier/devices` | Notifier with push enabled |
| Edit selected event fields | `PATCH /api/calendars/events/{id}` | [Draft only](doc/api.md#510-proposed-event-patch), no registered handler |

## 6 Database design

Users owns the SQLite `profiles` table. Calendars owns the sources, calendars,
subscriptions, grants, events, overrides and outbox. Notifier stores the inbox,
devices and pending deliveries separately. PostgreSQL 18 is the target for shared
calendar data. The local configuration uses SQLite.

The [ER diagrams and column definitions](doc/schema.md) show which relationships
the database enforces. A shared class needs one event regardless of the number of
subscribers. A personal override is unique per event and user. A read joins only the
current user's override. Calendar grants are unique per calendar and user.

For the 250 ms read target, the key question is how much history a weekly query
examines. On a synthetic PostgreSQL dataset of 100,000 events, the subscription
and calendar indexes narrowed the candidate set to 1,000 events for one reader.
The JSON slot filter returned 70 IDs in 3.896 ms of SQL execution. The remaining
930 checks explain why the date filter needs separate testing on long histories.
See [query plans and limitations](doc/schema.md#65-query-plans-and-latency).

## 7 Scaling to ten times the load

Holding the session mix constant gives the following design case.

| Metric | Baseline | 10× |
| --- | ---: | ---: |
| Daily active users | 50,000 | 500,000 |
| Sessions/day | 200,000 | 2,000,000 |
| HTTP requests/day | 6.4 million | 64 million |
| Mean / peak requests per second | 98.77 / 494 | 987.65 / 4,938 |
| Client traffic per day | 14.92 GiB | 149.15 GiB |
| Peak traffic | 9.89 Mbit/s | 98.86 Mbit/s |
| Storage per copy including reserve | 160.39 GiB | 1.57 TiB |

### 7.1 Proposed deployment

```mermaid
flowchart TB
    Client["Browsers"] --> LB["HTTPS load balancer"]
    LB --> Cache["Versioned static files"]
    LB --> G["Gateway replicas"]
    G --> Sessions[("Shared sessions · Redis")]
    G --> API["Replicas per service<br/>Users, Calendars, Scheduler, Notifier"]
    API -->|Writes and access checks| DB[("Primary databases<br/>One per owning service")]
    API -->|Authorized history| Read[("Read replicas")]
    DB -.->|Replication| Read
    Jobs["Workers with exclusive job claims<br/>RUZ, outbox and push"] --> DB
    Jobs --> Ext["RUZ and FCM"]
    classDef proposed fill:#006b61,color:#fff,stroke:#006b61
    class G,API,Jobs proposed
```

### 7.2 Bottlenecks and acceptance test

1. **Reduce repeated work.** Static assets and inbox polling account for 22 of 32 requests. Cache versioned assets and introduce a notification cursor. If polling still dominates, send change signals via server-sent events.
2. **Make replicas interchangeable.** Move Gateway sessions out of process memory and move Users profiles from a local SQLite file to a shared Users database before adding instances. Existing Redis refresh state covers only part of the session lifecycle.
3. **Keep permission checks current.** Use the primary for grants and revocations. Read history on replicas only after checking current access. Bound connection pools across all instances. If JSON scans dominate, index extracted time intervals as described in section 6.
4. **Avoid duplicate work.** Give one worker a time-limited claim on each source. Claim delivery batches atomically, retry expired claims and keep the existing recipient deduplication key. Run a single dispatcher per database until claims exist.
5. **Validate each step.** On an isolated deployment, replay the section 3 mix for 30 minutes at 494 requests/s, then repeat at about 4,940 requests/s. Include a group-wide change and a worker restart. Record route p95, failure ratio, pool wait, replica lag and age of the oldest queued item. Accept a replica count only when section 2 targets hold and the backlog drains.

## 8 Implementation and debugging

### 8.1 Team contributions

| Contributor | Examples from the repository |
| --- | --- |
| Гусейн Гусейнов | [Calendar permissions](https://github.com/Richmick/planner/commit/240f6f6), [task distribution](https://github.com/Richmick/planner/commit/09563af), [integration tests](https://github.com/Richmick/planner/commit/57d3277) and [FCM delivery](https://github.com/Richmick/planner/commit/d9b468e) |
| Михаил Рычков | [Gateway routing](https://github.com/Richmick/planner/commit/1650091), [JWT support](https://github.com/Richmick/planner/commit/55c5695), [Redis versioning](https://github.com/Richmick/planner/commit/71a65b3) and [RUZ synchronization](https://github.com/Richmick/planner/commit/d045763) |

### 8.2 Defects and regression checks

- **PostgreSQL deletion.** An event DELETE mixed SQL placeholder formats and could return 500. [4912e3b](https://github.com/Richmick/planner/commit/4912e3b) binds the actor as `$1` and the event as `$2`. The integration test checks the reader's denial, the writer's successful deletion and the repeat request.
- **Scheduling window.** A 45-minute task due at 10:00 can start at 09:15 and still use the remaining 45 minutes. [c105cde](https://github.com/Richmick/planner/commit/c105cde) separates the last start from the displayed deadline. Tests check that changing duration leaves the highlighted deadline in place.

## 9 Testing

### 9.1 Unit tests

The [C++ tests](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/tests/calendars/schedule.cpp) exercise Moscow time conversion,
exclusive import boundaries, duplicate lessons, room changes, stable lesson IDs and
invalid timetables. The [JavaScript tests](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/tests/frontend) exercise US1 and US2,
including pinned tasks, overlapping busy intervals, duration edits, forbidden drag
targets and a short gap that fits only the smaller task. Other tests cover session
recovery and late inbox responses after logout.

### 9.2 Integration tests

The [test harness](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/tests/integration/services.py) starts six services on local
ports using temporary databases. In the PostgreSQL run, Calendars and Notifier use
PostgreSQL 18 while Users stays on SQLite. The suite uses a local proxy to simulate
a lost acknowledgement and a local OAuth/FCM server to verify signed requests.
No real Firebase device or live RUZ server is required.

| Story | [Integration scenarios](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/tests/integration/test_planner.py) | Expected result |
| --- | --- | --- |
| US4 | `test_private_calendar`, `test_delegated_access` | A private calendar looks absent. A reader cannot promote themselves. A supervisor can grant write access. |
| US4 | `test_access_request`, `test_notifier_failure` | The owner receives the request. Access remains closed until approval. A failed submission creates no subscription. |
| US4 | `test_visibility_change_revokes_access`, `test_delete_event` | Changing visibility clears grants. Read-only users cannot delete events. |
| US3 | `test_outbox_retry`, `test_fcm_delivery` | A retry creates no duplicate inbox entry. OAuth is renewed after 401. A stale device is removed and a temporary 503 is retried. |

### 9.3 Results and reproducibility

Windows 11 x64, Release, [Notifier 9ad1a9a](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c). The Base CMake project
contains the load-test tool but does not register these four CTest groups.
Use a checkout of the linked snapshot for this run.

| CTest group | Coverage | Elapsed | Result |
| --- | --- | ---: | --- |
| `calendars` | 5 C++ tests, 24 assertions | 0.04 s | Passed |
| `frontend` | 28 Node.js tests | 0.27 s | Passed |
| `integration_sqlite` | 14 HTTP scenarios | 20.63 s | Passed |
| `integration_postgresql` | Same 14 scenarios | 28.78 s | Passed |

Wall time was **28.81 s** with two parallel groups.

With Drogon, libsodium and the dependencies in section 10 installed, use Python 3.8+,
SQLite 3.38+, Node.js, OpenSSL and PostgreSQL 18 tools (`initdb`, `pg_ctl`, `psql`)
on `PATH`. Run as a non-root user. In a fresh checkout, prepare `.ssl` first.

```sh
cmake -S . -B build/feature-pg -DCMAKE_BUILD_TYPE=Release -DPLANNER_TEST_POSTGRESQL=ON
cmake --build build/feature-pg --config Release --target build-all --parallel 3
ctest --test-dir build/feature-pg -C Release -N
ctest --test-dir build/feature-pg -C Release -j 2 --output-on-failure
```

Check the list from `-N` before interpreting the result. Missing Python or Node.js
can omit groups. Without the OpenSSL CLI the Firebase test can be skipped.

### 9.4 HTTP latency measurements

The [timing procedure and results](doc/verification.md) cover four operations,
each measured 100 times per database engine through Gateway. All 800 requests
returned the expected status. The largest p95 was **16.56 ms**. Requests ran
sequentially on loopback. Peak load, six years of history and delivery to a
real device still require separate tests.

## 10 Build and run

### 10.1 Local TLS files

Run the shell commands from a fresh checkout in Bash (Git Bash on Windows).
Skip certificate generation if `.ssl/gateway.key` and
`.ssl/gateway.cert.pem` already exist. Use the self-signed certificate only for
local development.

```sh
mkdir -p .ssl
MSYS_NO_PATHCONV=1 openssl req -x509 -newkey rsa:4096 -nodes -days 365 -subj /CN=localhost \
  -addext subjectAltName=DNS:localhost \
  -keyout .ssl/gateway.key -out .ssl/gateway.cert.pem
```

### 10.2 Docker Compose with SQLite

These instructions use the [Base Compose file](docker-compose.yml) and its
[five-process launcher](start-builded.sh). The image provides the build tools.
The source is mounted at runtime. Keep port 443 free. Run the first block on
the host and the second inside the container.

```sh
docker compose config --quiet
docker compose build planner
docker compose run --rm --service-ports planner bash
```

```sh
cd /app/build
mkdir -p service-executables/{config,db,logs,sha}
cmake -S /app -B . -DCMAKE_BUILD_TYPE=Release -DPLANNER_BUILD_INTEGRATION_TESTS=OFF
cmake --build . --target build-all --parallel 2
bash /app/start-builded.sh
```

The flag skips the separate load-test tool because Compose does not mount
`tests/`. Open `https://localhost/calendar`. The page should load before sign-in.
From another terminal, `curl -k -i https://localhost/api/calendars/calendars`
should return 401 without a session. Use `-k` only for this local self-signed check.

This is a disposable development container. Its SQLite files disappear on removal.
The supplied stack has no Redis service. Use password login with `remember_me`
set to false for this smoke check. Refresh needs reachable Redis and Drogon built
with Redis support. The [Dockerfile](docker/Dockerfile) does not explicitly install
the hiredis development package.

### 10.3 PostgreSQL profile

On the host, run the following before starting the Planner container.

```sh
docker compose --profile postgres config --quiet
docker compose --profile postgres up -d --wait postgres
docker compose --profile postgres run --rm --service-ports planner bash
```

Repeat the container build in 10.2. Before launching, edit the runtime copy
`/app/build/service-executables/config/calendars.json`. Use `postgresql`,
host `postgres`, port `5432`, database `calendars` and the development credentials
from Compose. Remove `filename` and the SQLite `PRAGMA` initialization query.
The [PostgreSQL schema](services/calendars/sql/001_schema.sql) runs on first
initialization of the named database volume. See the [database setup guide](services/calendars/README.md)
for existing installations.

**Verification status.** Both Compose configurations passed `docker compose config`.
The Docker engine was unavailable for a container startup test. The CTest results
in section 9 came from the native Windows build.

### 10.4 Native build

Use CMake, a C++23 toolchain with time-zone support, tzdata, libsodium, OpenSSL and
[Drogon](https://github.com/drogonframework/drogon/wiki/ENG-02-Installation) with
`drogon_ctl`, SQLite and PostgreSQL support. Provide the Drogon installation prefix
via `CMAKE_PREFIX_PATH` if needed. From the Base repository root with `.ssl` ready,
use a single-configuration generator for this layout.

```sh
mkdir -p build/service-executables/{config,db,logs,sha}
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPLANNER_BUILD_INTEGRATION_TESTS=OFF
cmake --build build --target build-all --parallel 2
cd build/service-executables
```

Start `planner-users`, `planner-frontend`, `planner-scheduler`, `planner-calendars`
and `planner-gateway` in separate terminals from that directory. The native
process must be allowed to listen on port 443. Relative configuration, certificate
and database paths resolve from the working directory. Back up any local Users
database before rebuilding Base because its post-build step copies the seed.

### 10.5 Windows and Conan

Install Conan and create a default profile once with `conan profile detect`.
With Drogon already installed, put the PostgreSQL `bin` directory on `PATH`
so Windows can find `libpq.dll`. Set `DROGON_ROOT` to the installation prefix.
From PowerShell in a new build tree, use the repository's Conan manifests.

```powershell
conan install conanfile_lib.txt -of build --build=missing
conan install . -of build --build=missing
cmake -S . -B build/native "-DCMAKE_PREFIX_PATH=$env:DROGON_ROOT" `
  "-DCMAKE_TOOLCHAIN_FILE=$PWD/build/conan_toolchain.cmake" `
  -DPLANNER_BUILD_INTEGRATION_TESTS=OFF
cmake --build build/native --config Release --target build-all --parallel 2
```

For the Notifier tests in 9.3 use the same prefix and toolchain with the
`build/feature-pg` directory, leave integration tests enabled and set
`PLANNER_TEST_POSTGRESQL=ON`. In a Visual Studio build the executables are in
the `Release` subdirectory. Base reads configuration relative to
`service-executables`. The [Notifier checkout](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c) uses a different layout
under `service-executables/lib/planner` and its own [push setup instructions](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/services/notifier/README.md).
