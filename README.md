# C++ planner microservice app

# 1 Idea

## 1.1 Problem

When there are a lot of tasks it is difficult to keep an up-to-date schedule, especially if you don't know enough about your tasks (start time, place, duration, etc.). When you need to reschedule existing tasks you often have to reorder them due to intersections, dependencies and limited resources. The same happens when you first build a schedule

The idea of this app is to automate such routine processes and make daily schedule management easier

## 1.2 User stories

- **When** some of my plans have changed **I want** to easily reorder nearby tasks and events without lots of handwork **in order to** update plans more often and keep them up to date
- **When** my study/work schedule is changed **I want** to recieve notifications **in order to** be able to build own plans with actual external schedule and do not miss appeared lessons
- **When** I have a lot of tasks **I want** to mix them lots of ways and build better schedule **in order to** optimize my productivity & workload

## 1.3 Load estimation

### 1.3.1 Assumes

| Parameter | Value | Comment |
| --- | --- | --- |
| Users | 50000 | Active users |
| Sessions | 4 per user => 200000 per day | Times when user interacts with server per day |
| Lost/new sessions or registrations | 5000 per day | Times users login/logup with login-password per day (higher load) |
| Data storage duration | 5 years | Data expire time |
| New records | per user per day => per day | Estimate of event creation per user per day |
| Session distribution | 18/24 hours => 0.75 | Distribution of users throughout the day |
| Session duration | 3 minutes | Average session duration (for intersections calculation) |
| Events per week | 10 per user | Stored data | 

### 1.3.2 Session traffic estimation

Rough traffic estimation for HTTP 1.1 + TLS (HTTPS) + large body compression (GZip) + static files caching

> [!NOTE]
> Experimental value is about 110kb without cacheing & 60 kiB with caching. Measured by wireshark with user scenario

#### Estimated average scenario

- TCP + TLS handshakes
- Frontend files obtaining
- Refresh user session
- Gain actual calendar data
- 6 data updates (insertions/changes/deletions)
- 2 weeks rescheduled

#### Assumed data overhead

- TLS handshake - ~7kiB
- HTTP 1.1 request with no body - ~ 700B (experimental)
- HTTP 1.1 response with no body - ~ 300B (experimental)

Therefore for single query overhead will be about 1kiB

#### Estimation

| Parameter | Value | Comment |
| --- | --- | --- |
| TLS overhead | ~7kiB | TLS handshake |
| Frontend | 10kiB (page) + 90 kiB (css + js) * 0.2 (cacheing) * 0.5 (body compression) + 10 http queries (both k304 & k200) => 29kiB | Rough files quering estimate |
| Gained data | 20 events * 300B (full data) * 0.5 (body compression) => 3kiB |  |
| Events changes | 6 | see scenario |
| Single event change | 200B (data) + 1 http query => ~1.2 kiB | Data change query |
| Reschedule query | 10 events * 200B (partial data) + 1 query => 3 kiB | Reschedule query |
| Traffic | 7kiB + 29kiB + 3kiB + 1.2kiB * 6 + 3kiB * 2 => 52.2kiB | Rough session traffic |

### 1.3.3 Stored data estimation

| Parameter | Value | Comment |
| --- | --- | --- |
| Account | 200B | Minimalistic data |
| Event data | 300B  | Average event data size |
| R/W | 20 read/6 change => 10R:3W ~= 3R:1W | See user scenario 1.3.2 |
| Events | 300B * 10 per week / 7d * 365.25d => 153kiB per year | Events data per year for single user |

### 1.3.4 Summary

| Parameter | Value | Comment |
| --- | --- | --- |
| Stored data | 153kiB per user per year * 50000 users * 5 years => 36.5GiB | Data during single expiration timeout |
| Traffic | 52.2kiB per session => 10GiB per day | See 1.3.1 & 1.3.2 |
| Average traffic during active time | 2.1GiB per day / 24h / (3600s/h) / 0.75 (day distribution) => ~162kiB/s | Average traffic per second (accounting day distribution) |

# 2 Solution

## 2.1 Software system

C4 level #1

Actors:
- User
- Administrator
- Planner web application
- Firebase Cloud Messaging
- ruz.spbstu.ru (or other calendar souces if implemented)

![net scheme](doc/actors_scheme.png)

## 2.2 Container

C4 level #2

This web application is based on 6 microservices: 4 REST API, 1 frontend and 1 gateway:

1.  gateway - backend gate (reverse proxy)
2.  frontend - static files + views
3.  users - users database API. It also performs passwords hashing
4.  calendar - calendars/events database API. It also updates calendars from external sources
5.  scheduler - reschedule computer
6.  notifier - service maintaining user notifications

![net scheme](doc/container_scheme.png)

## 2.3 API

Clients send JSON requests through Gateway. Keep the session cookie returned
at login. See the [HTTP API reference](doc/api.md) for request examples,
response fields, error codes and [Notifier extensions](doc/api.md#notifier-extensions).

| Operation | Endpoint |
| --- | --- |
| Register, sign in or sign out | `POST /api/auth/logup`, `POST /api/login`, `POST /api/logout` |
| Read a profile | `GET /api/users/{id}` |
| List or update source types | `GET` or `POST /api/calendars/sources` |
| List subscriptions or subscribe | `GET` or `POST /api/calendars/calendars` |
| Read a calendar | `GET /api/calendars/calendars/{id}` |
| Request or grant access | `POST /api/notifier/events`, `POST /api/calendars/calendars/{id}/access` |
| Read events by date or completion status | `GET /api/calendars/events?from=2026-10-24&to=2026-10-30`, `GET /api/calendars/events/active` |
| Submit event IDs | `POST /api/scheduler/calculate` |

## 2.4 Auth system

### 2.4.1 Authentication

The Users service verifies a salted password hash. When refresh is configured
and `remember_me` is enabled, login returns the JWT header and payload in
`refresh` and sets the signature in an HTTP-only cookie. Send both parts to
`POST /api/login` to renew the session.

## 2.4.2 Authorization

Gateway checks the session and supplies `user-id` and `user-name` to internal
handlers. Calendars checks ownership, visibility and grants on each read.

## 2.5 Notifications & external sources

Calendars writes changes from RUZ to an outbox in the same transaction as
the event. The relay forwards changes to subscribers with read access.
The [Notifier implementation](doc/api.md#notifier-extensions) stores a personal
inbox and can send web push notifications through Firebase Cloud Messaging.

## 2.6 Database schema

The [user and event schema](doc/schema.md) shows how profiles, calendar
subscriptions, access grants and personal event overrides fit together.
It includes the SQLite profile definition and compares event fields in
PostgreSQL and SQLite.

# 3 Setup

Native project setup for building with no docker

## 3.1 Drogon setup

There are some tips on top of [original Github Wiki](https://github.com/drogonframework/drogon/wiki/ENG-02-Installation "drogon Wiki ENG02 Installation") for drogon installation. Use any of them for Drogon installation

### 3.1.1 Windows

On windows you can install drogon dependencies with Conan package manager. Conan can be installed via python pip:

```shell
python.exe -m pip install --upgrade pip 
pip -v
pip install conan
```

Then you should setup compiller profile:

```shell
conan profile detect
```

Conan will show you path to profile (probably `C:\Users\<USER>\.conan2\profiles`). You can edit it and check with:

```shell
conan profile show -pr default
```

> [!NOTE]
> If you want to use PostgreSql, you should add postgreSql database installation path (like `<prefix>\PostgreSQL\19`\=`<postgres-root>`, same version is not required) to cmake search directories (e.g. add it to %path%) and add libpq.dll to windows search path (e.g. add `<postgres-root>\bin` to path)
> Another way is to uncomment `#libpq` inside `./conanfile.txt` (but it usually brokes linking drogon library to executables)

Clone Drogon:

```shell
git clone https://github.com/drogonframework/drogon.git
cd drogon
git submodule update --init
```

Build it (with your own `<PATH_TO_INSTALL>`):

```shell
mkdir build
cd build
conan install .. -pr default --output-folder . --build=missing
cmake .. -DCMAKE_TOOLCHAIN_FILE="conan_toolchain.cmake" -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_INSTALL_PREFIX=<PATH_TO_INSTALL> -DLIBPQ_BATCH_MODE=OFF
cmake --build . --parallel --target install
```

## 3.2 Project setup

Clone project with submodules:

```shell
git clone https://github.com/Richmick/planner.git
cd planner
```

Generate ssl certificates (openssl will request some data from stdin):

- with native openssl:

```shell
openssl req -x509 -newkey rsa:4096 -keyout gateway.key -out gateway.cert.pem -days 365 -nodes
```

- with docker:

```shell
docker compose up -d --build
docker compose exec -w /app/.ssl planner openssl req -x509 -newkey rsa:4096 -keyout gateway.key -out gateway.cert.pem -days 365 -nodes
exit
```

#### Windows

```shell
cd build
conan install ../conanfile_lib.txt -pr default --output-folder . --build=missing
conan install .. -pr default --output-folder . --build=missing
```

## 3.3 Usage

### 3.3.1 Build

Configure cmake from `./build` (add `--preset=conan-default` for Conan):

```shell
cmake ..
```

Build from `./build` (for multi-configuration build systems like Ninja & msvc you can specify configuration with `--config <configuration>`):

```shell
cmake --build . --parallel --target build-all
```

> [!NOTE]
> Gateway use 443 port by default. Thus running it can request for sudo and/or firewall rools

### 3.3.2 Install

If you want to install planner components after local build

### 3.3.3 Test

Running tests depends on Python 3.8+, SQLite 3.38+, Node JS installed. For multi-configuration generators, use the same configuration for the build and CTest. Useful additional flags are `--test-dir <build-directory>` and `-L <test-name>`

```shell
cd build
ctest -C Release --output-on-failure
```

Integration tests start Gateway, Users, Frontend, Calendars and Scheduler on local ports. Each run uses temporary databases and a local HTTP stub for Notifier.

Configure CMake with `-DPLANNER_TEST_POSTGRESQL=ON` to also run the integration test suite against PostgreSQL for Calendars. This requires Drogon with both database drivers and PostgreSQL 18+ tools (`initdb`, `pg_ctl`, `psql`) on `PATH`. Run as a non-root user so `initdb` can create the temporary cluster.

### 3.3.4 Docker

To start docker session inside `/app/build` (use same build sequence inside):

```shell
docker compose exec planner sh
```

Run all services inside docker:

```shell
../start-builded.sh
```

The calendars service uses SQLite by default. See the [calendars setup guide](services/calendars/README.md "services/calendars/README.md") for PostgreSQL startup and RUZ settings.

> [!NOTE]
> Containers use ports in exclusive mode. Thus you cannot run docker and executable on host system at the same time
