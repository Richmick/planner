# Notifier

`planner-notifier` listens on `127.0.0.1:5704` by default. Keep the port private.
The service trusts headers from Gateway and Calendars. Expose only Gateway to browsers.

Build the `planner-notifier` target or `build-all`. Pass the path to
[notifier.json](../../config/notifier.json) as the first argument to override
`../lib/planner/config/notifier.json`. Relative database paths use the process working directory.

The service creates its inbox table and index at startup. The default database is
`notifier.sqlite`. For PostgreSQL, create a separate `notifier` database, configure
the default Drogon client with `rdbms` set to `postgresql` and grant the service
permission to create tables there.

## Gateway API

- `GET /api/notifier/events` returns the signed-in user's 50 most recent notifications, newest first.
- `POST /api/notifier/events` goes through Calendars. It checks the requester and forwards the [access request](../calendars/README.md#calendar-access) to the calendar owner. A 202 response confirms storage. Granting access is a separate action.

Each entry contains `id`, `created_at` (UTC), `calendar_id` and `event`.
Access requests include the requester's `user_id` and requested `access`.
A `schedule-change` includes `event_id` and `change` (`insert`, `update` or `delete`).
Fetch event details through Calendars so current permissions apply.

## Internal delivery

Calendars sets `recipient-id` on both POST routes. For schedule changes it calls
`/api/notify` with the [outbox](../calendars/README.md#outbox) payload and the
outbox ID in `idempotency-key`. A unique constraint on the recipient and key
allows the sender to retry after a lost response. `GET /api/notifier/status`
is the health check.

## Web push

The inbox works without Firebase. Push delivery is still pending.
The server can use [Application Default Credentials](https://docs.cloud.google.com/docs/authentication/provide-credentials-adc)
to obtain a short-lived OAuth access token for [FCM HTTP v1](https://firebase.google.com/docs/cloud-messaging/send/v1-api).
Keep service credentials outside the repository and browser.
The browser needs [web push registration](https://firebase.google.com/docs/cloud-messaging/web/get-started)
and a service worker. Associate registrations with the signed-in account and
[remove stale registrations](https://firebase.google.com/docs/cloud-messaging/manage-tokens).
Send only the notification ID in a push and load the inbox through Gateway.
