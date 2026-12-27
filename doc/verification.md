# 9.4 HTTP latency measurements

[Project report and test results](../README.md#9-testing) · [API](api.md) · [SQL measurements](schema.md#65-query-plans-and-latency)

## 9.4.1 Method

This check exercises the user-facing path through Gateway for US4. It uses
the [Notifier integration fixture](https://github.com/Richmick/planner/blob/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c/tests/integration/services.py) on
Windows 11 x64, Release. Each engine starts with a fresh database. Users
always uses SQLite. Calendars and Notifier switch together.

1. Create an owner and a reader. Create a manual calendar, set it to protected
   in the fixture and add 20 unfinished, unscheduled events.
2. Check 403 for the reader, 202 for the access request and 204 for the owner's
   grant. Confirm 20 active tasks and one inbox entry.
3. For each operation, warm up with 10 calls and then issue 100 timed requests
   sequentially. The grant test repeats the same grant, exercising the update
   path and subscription conflict handling.
4. Use a fresh loopback HTTP connection on each call. Time through response body
   parsing with the Python monotonic performance counter. The median is the mean
   of the two middle samples. The empirical p95 is the 95th sorted sample out of 100.

## 9.4.2 Results

All values are milliseconds. Each cell contains **median / p95 / maximum**.

| Operation | SQLite | PostgreSQL 18 | Target p95 |
| --- | ---: | ---: | ---: |
| Reader · `GET /api/calendars/calendars/1` | 14.88 / 16.56 / 25.25 | 15.16 / 16.22 / 24.54 | 250 |
| Reader · `GET /api/calendars/events/active` | 14.29 / 16.43 / 25.06 | 15.04 / 16.42 / 27.41 | 250 |
| Owner · `GET /api/notifier/events` | 14.95 / 16.29 / 24.67 | 15.03 / 16.24 / 16.57 | 250 |
| Owner · `POST /api/calendars/calendars/1/access` | 13.85 / 16.34 / 26.56 | 15.22 / 16.56 / 27.07 | 500 |

These 800 measured exchanges completed with the expected status. No timed request
competed with another client. TLS, external timetable calls, real FCM delivery,
large histories and the peak workload were excluded. Small differences between
engines in this sample do not establish which one performs better at scale.

## 9.4.3 Reproduction

Use an isolated checkout of [9ad1a9a](https://github.com/Richmick/planner/tree/9ad1a9a9c793a6638f15b5663b9f47e488fa4c0c) with the six services built as
described in [section 9.3](../README.md#93-results-and-reproducibility). Run the
following Python from its repository root. Adjust `binaries` to the directory
containing the executables for a single-configuration generator. The fixture
creates its own accounts, temporary files, loopback listeners and PostgreSQL cluster.

```python
from pathlib import Path
from statistics import median
from time import perf_counter_ns
import sys
sys.path.insert(0, "tests/integration")
import database, services
from test_planner import register, CALENDARS, SOURCES, EVENTS, NOTIFIER

services.OPENSSL = None  # inbox only, no external push
binaries = Path("build/feature-pg/service-executables/Release").resolve()
for backend in (database.sqlite, database.postgres):
    with services.planner(binaries, backend) as (port, execute, proxy):
        owner = register(port, "owner")
        reader = register(port, "reader")
        owner.request("POST", SOURCES, 201, {"type_id": "manual", "description": "Manual"})
        data = {"source_type": "manual", "external_id": "team", "name": "Team"}
        cid = owner.request("POST", CALENDARS, 201, data)["calendar_id"]
        path = f"{CALENDARS}/{cid}"
        values = ",".join(f"({cid},'task-{i}')" for i in range(20))
        execute(f"UPDATE calendars SET visibility='protected' WHERE id={cid};"
                f"INSERT INTO events(calendar_id,name) VALUES {values};")
        grant = {"user_id": reader.user_id, "access": "r"}
        reader.request("GET", path, 403)
        reader.request("POST", NOTIFIER, 202, dict(grant, calendar_id=cid, event="access-request"))
        owner.request("POST", path + "/access", 204, grant)
        assert len(reader.request("GET", EVENTS + "/active")) == 20
        assert len(owner.request("GET", NOTIFIER)) == 1
        for client, method, url, code, body in [
            (reader, "GET", path, 200, None),
            (reader, "GET", EVENTS + "/active", 200, None),
            (owner, "GET", NOTIFIER, 200, None),
            (owner, "POST", path + "/access", 204, grant)
        ]:
            times = []
            for i in range(110):
                start = perf_counter_ns()
                client.request(method, url, code, body)
                if i >= 10:
                    times.append((perf_counter_ns() - start) / 1e6)
            print(backend.__name__, method, url, round(median(times), 2),
                  round(sorted(times)[94], 2), round(max(times), 2))
```

## 9.4.4 Remaining acceptance checks

| Test | Pass condition | Status |
| --- | --- | --- |
| Baseline and 10× traffic | Run the [peak mix](../README.md#72-bottlenecks-and-acceptance-test) with TLS and enough simultaneous clients to sustain the target rate. Verify each route separately and include errors in the reliability count. | Pending |
| History growth | Repeat the weekly read with six years of records, multiple slots per event, personal overrides and concurrent updates. Track the scanned-to-returned row ratio and the storage multiplier. | Pending |
| Change propagation | Measure from the event transaction commit to the new entry appearing in an active tab. Include the relay interval and the poll delay. Check p95 ≤ 6 minutes with working upstreams. | Pending |
| Push display | With a test account and a registered browser, distinguish inbox storage, FCM acceptance and display by the OS. | Only local OAuth and FCM emulation covered |
| Container startup | Build the Compose image, start the services and verify the HTML page, login and calendar read with each database configuration. | Compose configuration validated only |
