#include "inbox.hpp"
#include "../push/queue.hpp"
#include <coro.hpp>

#include <charconv>
#include <cstdint>
#include <string_view>

namespace api::notifier
{
	std::int64_t inbox::header_id(std::string_view value)
	{
		std::int64_t id = 0;
		const char* end = value.data() + value.size();
		const auto result = std::from_chars(value.data(), end, id);
		return result.ec == std::errc{} && result.ptr == end && id > 0 ? id : 0;
	}

	namespace
	{
		bool valid_id(const Json::Value& id)
		{
			return id.isIntegral() && id.isInt64() && id.asInt64() > 0;
		}

		bool valid_request(const Json::Value& body)
		{
			if (body["event"] != "access-request" || !valid_id(body["user_id"])) return false;
			const auto& access = body["access"];
			return access == "r" || access == "w" || access == "s";
		}

		bool valid_change(const Json::Value& body)
		{
			if (body["calendar_type"] != "ruz" || !valid_id(body["event_id"])) return false;
			const auto& change = body["change"];
			return change == "insert" || change == "update" || change == "delete";
		}

		response_t database_error(const drogon::orm::DrogonDbException& error)
		{
			LOG_ERROR << "Notifier database error: " << error.base().what();
			return response::new_error(code::k500_internal, "DB_ERROR", "Notifier database error");
		}
	}

	void init_database()
	{
		const auto db = drogon::app().getDbClient();
		const bool postgres = db->type() == drogon::orm::ClientType::PostgreSQL;
		std::string schema = "CREATE TABLE IF NOT EXISTS notifications (";
		schema += postgres ? "id BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
				: "id INTEGER PRIMARY KEY,";
		schema += " recipient_id BIGINT NOT NULL, source_id TEXT, calendar_id BIGINT NOT NULL,"
				" kind TEXT NOT NULL, requester_id BIGINT, access TEXT, event_id BIGINT,"
				" created_at TEXT NOT NULL, UNIQUE (recipient_id, source_id))";
		db->execSqlSync(schema);
		db->execSqlSync("CREATE INDEX IF NOT EXISTS notifications_inbox ON notifications (recipient_id, id DESC)");
		init_push();
	}

	void inbox::initPathRouting()
	{
		ADD_METHOD_TO(inbox::receive, "/api/notify", drogon::Post);
		ADD_METHOD_TO(inbox::receive, "/api/notifier/events", drogon::Post);
		ADD_METHOD_TO(inbox::list, "/api/notifier/events", drogon::Get);
		ADD_METHOD_TO(inbox::device, "/api/notifier/devices", drogon::Put, drogon::Delete);
		ADD_METHOD_TO(inbox::config, "/api/notifier/config", drogon::Get);
	}

	drogon::Task<> inbox::receive(request_t request, response_callback callback)
	{
		const auto recipient = header_id(request->getHeader("recipient-id"));
		if (!recipient || !request->getHeader("user-id").empty())
			co_return callback(response::new_403_forbidden());

		const auto& json = request->getJsonObject();
		if (!json || !json->isObject() || !valid_id((*json)["calendar_id"]))
			co_return callback(response::new_400("INVALID_NOTIFICATION", "Expected a calendar ID"));

		const Json::Value& body = *json;
		const auto calendar = body["calendar_id"].asInt64();
		const bool change = request->getPath() == "/api/notify";
		const auto& key = request->getHeader("idempotency-key");
		if (change && (key.empty() || key.size() > 64 || !valid_change(body)))
			co_return callback(response::new_400("INVALID_CHANGE", "Invalid outbox event"));
		if (!change && !valid_request(body))
			co_return callback(response::new_400("INVALID_REQUEST", "Invalid access request"));

		try
		{
			auto tx = co_await drogon::app().getDbClient()->newTransactionCoro();
			drogon::orm::Result inserted{nullptr};
			if (change)
			{
				inserted = co_await tx->execSqlCoro(
						"INSERT INTO notifications (recipient_id, source_id, calendar_id, kind, event_id, created_at)"
						" VALUES ($1, $2, $3, $4, $5, $6) ON CONFLICT (recipient_id, source_id) DO NOTHING RETURNING id",
						recipient, key, calendar, body["change"].asString(), body["event_id"].asInt64(), utc_now());
			}
			else
			{
				inserted = co_await tx->execSqlCoro(
						"INSERT INTO notifications (recipient_id, calendar_id, kind, requester_id, access, created_at)"
						" VALUES ($1, $2, 'access-request', $3, $4, $5) RETURNING id",
						recipient, calendar, body["user_id"].asInt64(), body["access"].asString(), utc_now());
			}
			const bool enqueue = push_enabled() && !inserted.empty();
			size_t devices = 0;
			if (enqueue)
			{
				const auto queued = co_await tx->execSqlCoro("INSERT INTO push_queue (notification_id, device_id)"
						" SELECT $1, id FROM push_devices WHERE user_id = $2",
						inserted.front()["id"].as< std::int64_t >(), recipient);
				devices = queued.affectedRows();
			}
			co_await coro::commit(std::move(tx));
			if (enqueue)
			{
				LOG_INFO << (devices ? "FCM queued" : "FCM skipped, no registered devices")
						<< " notification=" << inserted.front()["id"].as< std::int64_t >() << " devices=" << devices;
			}
			co_return callback(response::new_response(drogon::k202Accepted));
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
		catch (const std::exception&)
		{
			LOG_ERROR << "Could not commit notification and push queue entries";
			co_return callback(response::new_error(code::k500_internal, "DB_ERROR", "Could not store notification"));
		}
	}

	drogon::Task<> inbox::list(request_t request, response_callback callback)
	{
		const auto user = header_id(request->getHeader("user-id"));
		if (!user) co_return callback(response::new_401_unauthorized());

		try
		{
			const auto rows = co_await drogon::app().getDbClient()->execSqlCoro(
					"SELECT id, calendar_id, kind, requester_id, access, event_id, created_at"
					" FROM notifications WHERE recipient_id = $1 ORDER BY id DESC LIMIT 50", user);
			Json::Value events(Json::arrayValue);
			for (const auto& row: rows)
			{
				Json::Value item;
				item["id"] = row["id"].as< std::int64_t >();
				item["calendar_id"] = row["calendar_id"].as< std::int64_t >();
				item["created_at"] = row["created_at"].as< std::string >();
				if (!row["requester_id"].isNull())
				{
					item["event"] = "access-request";
					item["user_id"] = row["requester_id"].as< std::int64_t >();
					item["access"] = row["access"].as< std::string >();
				}
				else
				{
					item["event"] = "schedule-change";
					item["change"] = row["kind"].as< std::string >();
					item["event_id"] = row["event_id"].as< std::int64_t >();
				}
				events.append(std::move(item));
			}
			auto result = response::new_json(std::move(events));
			result->addHeader("Cache-Control", "no-store");
			co_return callback(result);
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
	}
}
