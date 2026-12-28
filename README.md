# C++ planner microservice app

links:
- [1. Idea](#1-idea)
- [1.1 Problem](#11-problem)
- [1.2 User stories](#12-user-stories)
- [1.3 Load estimation](#13-load-estimation)
- [2 Solution](#2-solution)
- [2.1 Software system](#21-software-system)
- [2.2 Container](#22-Container)
- [2.3 API](#23-api)
- [2.4 Auth system](#24-auth-system)
- [2.5 Notifications & external sources](25-notifications--external-sources)
- [2.6 Databases](#26-databases)
- [2.7 Configuration](#27-configuration)
- [2.8 Setups](#28-setups)
- [3 Setup](#2-setup)
- [3.1 Drogon setup](#31-drogon-setup)
- [3.2 Project setup](#32-project-setup)
- [3.3 Usage](#33-usage)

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
| Data storage duration | 6 years | Data expire time |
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
- Gain last notifications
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
| Gained notifications | 10 notifications * 150B * 0.5 (body compression) => 750B ~= 0.75kiB | Notifications load |
| Gained data | 20 events * 300B (full data) * 0.5 (body compression) => 3kiB | Events load |
| Events changes | 6 | see scenario |
| Single event change | 200B (data) + 1 http query => ~1.2 kiB | Data change query |
| Reschedule query | 10 events * 200B (partial data) + 1 query => 3 kiB | Reschedule query |
| Traffic | 7kiB + 29kiB + 0.75kiB + 3kiB + 1.2kiB * 6 + 3kiB * 2 => 53kiB | Rough session traffic |

### 1.3.3 Queries

QPS is calculated for 18-hours day basemens (see day distribution in 1.3.1)

| Parameter | Value | Target latency | Comment |
| --- | --- | --- | --- |
| Notifications | 3 per user per week => 21.4k/day, 0.25 QPS (whole day) | - | FCM notifications |
| Notifications load | 1 per session => 200k/day, 3.1 QPS | <3s | Notificator get queries |
| Scheduler | 2 per session => 400k/day, 6.2 QPS | <5s | Rescheduling queries |
| Calendars | 6 per session => 1200k/day, 18.5 QPS | <1s | Calendars updates |
| Calendars load | 1 per session => 200k/day, 3.1 QPS | <3s | Calendars get queries |
| Users password logins | 5k/day, 0.08 QPS | <5s | New session starts (0.2s) |
| Users session refresh | 200k sessions/day - 5k/day => 195k/day, 3.0 QPS | <1s | Session refreshes |
| Frontend | 10 per session => 2000k/day, 30.9 QPS | <3s | Get frontend resources (k200 + k304) |
| Gateway | (21.4 + 200 + 400 + 1200 + 200 + 5 + 195 + 2000)k/day => 4226.4k/day, 65.2 QPS | - | Sum queries |


### 1.3.4 Stored data estimation

| Parameter | Value | Comment |
| --- | --- | --- |
| Account | 200B | Minimalistic data |
| Session | 100B | Id-Id strings pair + node data |
| Sessions per user | 2 | Avg sessions per user |
| Event data | 300B  | Average event data size |
| Notification data | 200B  | Average notification size |
| R/W | 20 read/6 change => 10R:3W ~= 3R:1W | See user scenario 1.3.2 |
| Events | 300B * 10 per week / 7d * 365.25d => 153kiB per year per user | Events data per year for single user |
| Notifications | 200B * 3 per week / 7d * 365.25d => 30.6kiB per year per user | Events data per year for single user |
| Sessions storage | 100B * 2 sessions/user * 50k users => 9.5MiB | Redis storage |
| Profiles storage | 200B * 50k users * 3 (users rotation coef) => 28.6MiB | Profiles storage |
| Calendars storage | 153kiB per user * 50k users * 6 years => 43.8GiB | Calendars storage |
| Notifications storage | 30.6kiB * 50k users * 6 years => 8.8GiB | Redis storage |

### 1.3.5 Summary

| Parameter | Value | Comment |
| --- | --- | --- |
| Cache data | 9.5MiB | Redis data |
| Persistent data | 28.6MiB + 43.8GiB + 8.8GiB => 52.6GiB | Stored data during single expiration timeout |
| Traffic | 52.2kiB per session => 10GiB per day | See 1.3.1 & 1.3.2 |
| Queries | 4226.4k/day, 65.2 QPS | Sum queries |
| Average traffic during active time | 2.1GiB per day / 24h / (3600s/h) / 0.75 (day distribution) => ~162kiB/s | Average traffic per second (accounting day distribution) |

### 1.3.6 Scaling

Scaling can be reached through increasing existing instances' resources (e.g. threads, disk size) and/or spawning new service instances.
Considering estimated database load, sharding will probably be unneccessary

If load increased 10 times then QPS will be about 652 QPS & storage about 0.5TiB & 0.1 GiB cache & ~1.6MiB/s traffic. Still possible to manage with default configuration (+- correct threads count)

If load increased 100 times then QPS will be about 6.5k QPS & storage about 5TiB & 1 GiB cache & ~16MiB/s traffic. It will require introducing cold database or segmentation. Also users and scheduler services may request more copies for calculations work

```mermaid
flowchart TB
    ProfilesDB[Profiles database]
    RedisDB[Sessions cache]
    subgraph UsersService[Users Service]
        users1[Users copy 1]
        users2[Users copy 2]
        usersN[Users copy N]
    end

    subgraph SchedulerService[Scheduler Service]
        scheduler1[Scheduler copy 1]
        scheduler2[Scheduler copy 2]
        schedulerN[Scheduler copy N]
    end
    gateway[Gateway]

    users1 --> ProfilesDB
    users2 --> ProfilesDB
    usersN --> ProfilesDB
    users1 --> RedisDB
    users2 --> RedisDB
    usersN --> RedisDB

    gateway --> users1
    gateway --> users2
    gateway --> usersN
    gateway --> scheduler1
    gateway --> scheduler2
    gateway --> schedulerN
```

# 2 Solution

## 2.1 Software system

C4 level #1 (`System context`)

Actors:
- User
- Administrator
- Planner web application
- Firebase Cloud Messaging (FCM)
- ruz.spbstu.ru (or other calendar souces if implemented)

```mermaid
C4Context
    Person(user, "User", "Plans his tasks and follows groups")
    Person(admin, "Administrator", "Manages external sources and monitor work")
	System(webapp, "Web-planner", "Data storage, automatic data renewer & rescheduler")
    System_Ext(ruz, "ruz.spbstu.ru", "University calendars")
    System_Ext(fcm, "FCM", "Notification delivery")

    Rel(webapp, ruz, "Sync calendars", "HTTPS")
    Rel(webapp, fcm, "Send user-notifications", "HTTPS + OAuth")
    Rel(user, webapp, "Editing calendars-events")
    Rel(admin, webapp, "Manages access & active sources")
```

## 2.2 Container

C4 level #2 (`Container`)

This web application is based on 6 microservices: 4 REST API, 1 frontend and 1 gateway:

1.  gateway - backend gate (reverse proxy)
2.  frontend - static files + views
3.  users - users database API. It also performs passwords hashing
4.  calendar - calendars/events database API. It also updates calendars from external sources
5.  scheduler - reschedule computer
6.  notifier - service maintaining user notifications
7.  postgres - databases (x3)
8.  redis - nosql database for refresh token authentication support

```mermaid
C4Container
    Person(user, "User", "Works through web frontend")
    Person(admin, "Administrator", "Works through web frontend")
    System_Ext(ruz, "ruz.spbstu.ru", "Http json API server")
    System_Ext(fcm, "FCM", "Authenticated notification delivery")

    System_Boundary(webapp, "Web-planner") {
        Container(gateway, "Gateway", "Drogon", "Active session management, TLS encryption/decryption, redirecting + load balancing")
        Container(users, "User profiles service", "Drogon, libsodium", "Profiles, refresh tokens & password hashing")
        ContainerDb(profilesdb, "Profiles database", "PostgreSQL", "User profiles")
        ContainerDb(redis, "Session versioning database", "Redis", "Actual refresh tokens versions")
        Container(calendars, "Calendars service", "Drogon", "Calendars/events, external sources sync")
        ContainerDb(calendarsdb, "Calendars database", "PostgreSQL", "Calendars, events, calendars access rights, metadata")
        Container(notificator, "Notificator", "Drogon", "Notifications storage + FCM casting")
        ContainerDb(notificationsdb, "Notifications database", "PostgreSQL", "Notifications only")
        Container(frontend, "Frontend service", "Drogon, CSP rendering", "Rendering, static content")
        Container(scheduler, "Scheduler", "Drogon", "Schedule optimizer")
    }

	Rel(user, gateway, "Requests to api & frontend", "HTTPS")
	Rel(admin, gateway, "Requests to api & frontend", "HTTPS")

	Rel(gateway, frontend, "Unauthorized proxing", "HTTP")
	Rel(gateway, users, "Proxing", "HTTP")
	Rel(gateway, calendars, "Proxing", "HTTP")
	Rel(gateway, scheduler, "Proxing", "HTTP")
	Rel(gateway, notificator, "Proxing", "HTTP")
	
	Rel(notificator, fcm, "Deliver notification", "HTTPS")
	Rel(calendars, ruz, "Calendars sync", "HTTPS")
	Rel(calendars, notificator, "Outbox changes delivery", "HTTP")
	
	Rel(users, profilesdb, "SQL queries", "PostgreSQL Wire Protocol")
	Rel(users, redis, "Keys management", "Redis Serialization Protocol")
	Rel(calendars, calendarsdb, "SQL queries", "PostgreSQL Wire Protocol")
	Rel(notificator, notificationsdb, "SQL queries", "PostgreSQL Wire Protocol")
```

## 2.3 API

Basically API is organized like:

Profiles:

- `/api/auth/logup` POST - create new account
- `/api/login` POST - login with password or refresh session
- `/api/logout` POST - remove session
- `/api/users/{id}` GET - get user info

Calendars

- `/api/calendars/sources` GET request static calendar source types
- `/api/calendars/events/{id}` GET, DELETE, PUT Operations on event object
- `/api/calendars/events?from=2026-10-24&to=2026-10-30` GET Request events with parameters
- `/api/calendars/events/active` GET Request active events
- `/api/calendars/calendars/{id}` GET, DELETE, PUT Operations on calendar object
- `/api/calendars/calendars/{id}/access` POST request calendar access (from owner/admin)
- `/api/calendars/calendars` GET (get connected with user), POST (create)

Scheduler

- `/api/scheduler/calculate` POST Reschedule events

Notifier

- `/api/notifier/events` POST Request active notifications

API calls accepts JSON objects (obligatory passing header `Content-Type`) and returns JSON objects (with no options)

**All api calls except `/api/auth/logup` & `/api/login` requires user to be logged in**

More detailed description is [here](doc/api.md)

## 2.4 Auth system

### 2.4.1 Authentication

User can always log in with login-password pair but it requires salted password hashing by special algorithms which requires some time. If he checks flag `remember_me` then server will generate refresh JWT token. Such token is transmitted in response partly as a part of a JSON object (field `refresh` - JWT header & payload) and partly as http-only cookie (JWT signature). And this token can be used once to refresh a session which is way faster.

### 2.4.2 Authorization

Gateway maintains access sessions and rejects unauthorized clients. If user has already logged in gateway appends user id and role to every passing request as a header except URLs supporting unauthorized access

### 2.4.3 Crypto

Passwords are stored as salted hashes with Aargon algorithm family (libsodium implementation uses aargon2). Hashing preset is light but it still takes abut 0.2s for calculating hash

JWT tokens are signed with HMAC SHA256 hash. Implementation provides key-id & session-id & token-id management as well as multiple supported keys. Thus it is possible to rotate keys.
Tokens are versioned and can be used only once (server will generate new one with every usage). If any old token will be used again then session will be invalidated by its id.
Sessions are connected to login with password

## 2.5 Notifications & external sources

Notifications are implemented via Firebase Cloud Messaging (FCM) system. Most common use case is schedule update

External schedules are updated by calendars service and it uses outbox pattern to ensure notification delivery for all calendar subscribers

## 2.6 Databases

Project can be build for SQLite and PostgreSQL as main databases. Also Redis can be used for refresh tokens support (can be disabled in `config/users.json`)

Database schemes can be found here:
- [notifications](services/notifier/sql/scheme.sql)
- [calendars](services/calendars/sql/scheme.sql)
- [profiles](services/users/sql/init.sh)

### 2.6.1 Database load

Database load & storage size restrictions are small enough for PostgreSQL. Currentt implementation adds indexes on events (by event's end), notifications (by ids) & some smaller indexes.
Mostly data can be described as hot/cold and hot ones are the last ones 

## 2.7 Configuration

Services uses drogon JSON configs with custom settings. Default configuration assumes single instances per service and deployment both as native executables and docker images

## 2.8 Setups

There are 3 main setups: debug on native machine, release on native machine and release with docker. Yet it is possible to use docker builder as debug setup, but it is basically uncovered.

- Debug on native machine. Uses cmake & cmake --build for easily rebuilding project and using IDEs. [More info](#332-build)
- Release on native machine. Uses cmake --install eith coping certain components (usually bin & assets). [More info](#333-install)
- Release with docker. Uses prebuilt docker image with essential components as builder and ubuntu image as runner. Generates runner images for all services. [More info](#335-docker)

# 3 Setup

Native project setup for building with no docker. **If you want only to deploy docker images - see [3.3.4](#335-docker)**

## 3.1 Drogon setup

There are some tips on top of [original Github Wiki](https://github.com/drogonframework/drogon/wiki/ENG-02-Installation "drogon Wiki ENG02 Installation") for drogon installation.
Original guide is prefferable unless you build for windows

### 3.1.1 Windows

On windows you can install drogon dependencies with Conan package manager. Conan can be installed via python pip:

```shell
python.exe -m pip install --upgrade pip 
pip -v
pip install conan
```

Then you should scan for your compiller profile:

```shell
conan profile detect
```

Conan will show you path to generated profile (probably `C:\Users\<USER>\.conan2\profiles`). You can edit it and check with:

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
docker run --name planner-builder -it -w /app/ssl richmick/drogon-builder:v0 openssl req -x509 -newkey rsa:4096 -keyout gateway.key -out gateway.cert.pem -days 365 -nodes
docker cp planner-builder:/app/ssl ./.ssl
```

#### Windows

```shell
cd build
conan install ../conanfile_lib.txt -pr default --output-folder . --build=missing
conan install .. -pr default --output-folder . --build=missing
```

## 3.3 Usage

### 3.3.1 Configure

Before start you should configure passwords **if you use docker or postgresql**:

- `./docker-compose.yaml` [here](docker-compose.yaml) POSTGRES_PASSWORD, CALENDARS_PASSWORD, PROFILES_PASSWORD, NOTIFICATIONS_PASSWORD
- `config/users.json` [for native postgres](config/users.json) & [for docker](config/docker/users.json) db_clients.passwd (same as PROFILES_PASSWORD)
- `config/calendars.json` [for native postgres](config/calendars.json) & [for docker](config/docker/calendars.json) db_clients.passwd (same as CALENDARS_PASSWORD)
- `config/notifier.json` [for native postgres](config/notifier.json) & [for docker](config/docker/notifier.json) db_clients.passwd (same as NOTIFICATIONS_PASSWORD)

### 3.3.2 Build

Configure cmake from `./build` (add `--preset=conan-default` for Conan):

```shell
cmake ..
```

Build from `./build` (for multi-configuration build systems like Ninja & msvc you can specify configuration with `--config <configuration>`):

```shell
cmake --build . --config Release --parallel --target build-all
```

> [!NOTE]
> Gateway use 443 port by default. Thus running it can request for sudo and/or firewall rools

### 3.3.3 Install

If you want to install planner components after local build

### 3.3.4 Test

Unit-tests & integration tests are automized and embedded into GitHub Actions. Also handwork testing with docker-compose is assumed for developing by default. 

Running tests depends on Python 3.8+, SQLite 3.38+, Node JS installed. For multi-configuration generators, use the same configuration for the build and CTest. Useful additional flags are `--test-dir <build-directory>` and `-L <test-name>`

```shell
cd build
ctest -C Release --output-on-failure
```

Integration tests start Gateway, Users, Frontend, Calendars and Scheduler on local ports. Each run uses temporary databases and a local HTTP stub for Notifier.

Configure CMake with `-DPLANNER_TEST_POSTGRESQL=ON` to also run the integration test suite against PostgreSQL for Calendars. This requires Drogon with both database drivers and PostgreSQL 18+ tools (`initdb`, `pg_ctl`, `psql`) on `PATH`. Run as a non-root user so `initdb` can create the temporary cluster.

### 3.3.5 Docker

Docker is build with custom builder image pushed into Docker Hub ([Dockerfile](docker/builder/Dockerfile)). Building is multi-staged: dev image is ~2.3GiB, runner images are ~200MiB/image (Ubuntu). Service can be deployed with docker compose

Before build you should [change passwords (use ./config/docker/*)](#331-configure) and generate ssl:

```shell
docker run --name planner-builder -it -w /app/ssl richmick/drogon-builder:v0 openssl req -x509 -newkey rsa:4096 -keyout gateway.key -out gateway.cert.pem -days 365 -nodes
docker cp planner-builder:/app/ssl ./.ssl
```

Run will be startted like this: (or with -d (detached), --build (for rebuild check))
```shell
docker compose up
```
