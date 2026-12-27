# Notifier

`planner-notifier` listens on `127.0.0.1:5704` by default. Keep the port private.
The service trusts headers from Gateway and Calendars. Expose only Gateway to browsers.

Build the `planner-notifier` target or `build-all`. Pass the path to
[notifier.json](../../config/notifier.json) as the first argument to override
`../lib/planner/config/notifier.json`. Relative database paths use the process working directory.

The service creates its tables and indexes at startup. The default database is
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

Push is disabled by default. Local inbox delivery works without Firebase.
Build Notifier with OpenSSL and a TLS-enabled Drogon installation.

1. Enable the Firebase Cloud Messaging HTTP v1 API in the Firebase project.
   Give a service account permission to send FCM messages in that project.
   Store its JSON key outside the repository and the web root. Set
   `GOOGLE_APPLICATION_CREDENTIALS` to the absolute path for the Notifier process.
   This implementation reads a service account file directly.
2. Register a web app in the same project and create a
   [VAPID key pair](https://firebase.google.com/docs/cloud-messaging/web/get-started).
   Copy `config/notifier.json` to `config/notifier.local.json`. Set
   `custom_config.fcm.enabled` to `true`. Under `custom_config.fcm.web`, copy
   `apiKey`, `appId` and `messagingSenderId` from the web app settings and set
   `vapidKey` to the **public** VAPID key. Notifier reads `project_id` from the service account.
3. Pass the local configuration path to `planner-notifier`. Keep the working directory
   consistent with the database path. Serve the application via HTTPS or localhost.
   Sign in, open **Расписание → Уведомления** and enable push in that browser.
4. Request access to a protected calendar from a different account. The owner should
   receive a notification. With the calendar open in the foreground, the inbox refreshes.
   In the background, clicking the system notification opens the inbox.

### Checking delivery

Run Notifier with the default `INFO` level and follow its stdout. In PowerShell,
use `Select-String 'FCM|OAuth'` on the output to filter the messages.

| Log entry | Meaning |
| --- | --- |
| `FCM disabled` or `FCM not configured` | Only the inbox is active. Check `custom_config.fcm.enabled` in the file passed to Notifier. |
| `Notifier failed` | If push is enabled, verify that the process can read the service account file named by `GOOGLE_APPLICATION_CREDENTIALS`. |
| `FCM browser registration unavailable` | Fill in the listed web settings. Existing device registrations can still receive pushes. |
| `FCM dispatcher started` | Local initialization succeeded. Check the project and endpoint. OAuth runs when the first push is sent. |
| `FCM skipped` | The inbox entry was saved but the recipient has no registered devices. |
| `FCM queued` | Follow the same `notification=` number through the per-device attempts. |
| `FCM OAuth token obtained` | Authentication succeeded. Later sends can reuse the token. |
| `FCM accepted message` | FCM accepted the request. Display on the device is still unconfirmed. |
| `FCM retry scheduled` | Check the preceding OAuth or FCM error and the delay before the next attempt. |
| `UNREGISTERED` or `dropping push` | Delivery to this device ended. The inbox entry remains available. |

The numeric `device=` field is a local database ID. Keep credentials, tokens
and installation IDs out of logs and bug reports.

### Device API

The gateway supplies the user ID. `GET /api/notifier/config` returns the public web
settings or an empty object if push is disabled. `PUT /api/notifier/devices` registers
one installation with `{"fid":"<Firebase installation ID>"}`. Existing clients may send
`{"token":"<FCM registration token>"}` instead. `DELETE` uses the same path and body.
One account may have several devices. Unregister a device before switching accounts.

### Sending and retries

Notifier signs an [OAuth 2.0 service account assertion](https://developers.google.com/identity/protocols/oauth2/service-account)
with OpenSSL and requests the `firebase.messaging` scope. It caches the access token
in memory and refreshes it one minute before expiry or once after HTTP 401.

An inbox insert and its per-device queue entries commit together. Run one Notifier
dispatcher per database. It sends a generic notification and a notification ID via
[FCM HTTP v1](https://firebase.google.com/docs/cloud-messaging/send/v1-api).
HTTP 202 acknowledges storage. A timeout after FCM accepts a message can lead to
duplicate delivery. Temporary failures use exponential backoff with up to eight
attempts. HTTP 429 delays retries by at least one minute. Numeric `Retry-After`
values extend the delay. `UNREGISTERED` removes the device and pending deliveries.
An HTTP 400 drops the individual push. The inbox entry remains available.

The integration suite uses the OpenSSL CLI to generate temporary credentials,
verifies JWT signatures and simulates OAuth and FCM on loopback. It sends no
messages to Google. The test-only `emulator_port` setting requires a synthetic
account under the `.invalid` domain.
