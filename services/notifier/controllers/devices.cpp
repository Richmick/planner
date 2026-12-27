#include "inbox.hpp"
#include "../push/queue.hpp"

namespace api::notifier
{
	void inbox::config(const request_t& request, response_callback&& callback)
	{
		if (!header_id(request->getHeader("user-id"))) return callback(response::new_401_unauthorized());
		auto result = response::new_json(web_config());
		result->addHeader("Cache-Control", "no-store");
		callback(result);
	}

	drogon::Task<> inbox::device(request_t request, response_callback callback)
	{
		const auto user = header_id(request->getHeader("user-id"));
		if (!user) co_return callback(response::new_401_unauthorized());
		if (!push_enabled())
		{
			LOG_WARN << "FCM device request rejected: push disabled";
			co_return callback(response::new_error(drogon::k503ServiceUnavailable, "PUSH_DISABLED", "FCM is disabled"));
		}

		const auto& body = request->getJsonObject();
		if (!body || !body->isObject() || body->isMember("token") == body->isMember("fid"))
			co_return callback(response::new_400("INVALID_DEVICE", "Provide a single FID or registration token"));

		const std::string type = body->isMember("fid") ? "fid" : "token";
		const auto& value = (*body)[type];
		const auto target = value.isString() ? value.asString() : std::string{};
		const auto allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
		if ((type == "fid" && (target.size() != 22 || target.find_first_not_of(allowed) != std::string::npos))
				|| (type == "token" && (target.empty() || target.size() > 2048
					|| target.find_first_not_of(std::string(allowed) + ":.=") != std::string::npos)))
			co_return callback(response::new_400("INVALID_DEVICE", "Invalid FCM target"));

		const auto db = drogon::app().getDbClient();
		try
		{
			if (request->method() == drogon::Delete)
			{
				const auto removed = co_await db->execSqlCoro(
						"DELETE FROM push_devices WHERE user_id = $1 AND target = $2", user, target);
				LOG_INFO << "FCM device registrations removed=" << removed.affectedRows();
			}
			else
			{
				const auto registered = co_await db->execSqlCoro(
						"INSERT INTO push_devices (user_id, target, target_type) VALUES ($1, $2, $3)"
						" ON CONFLICT (target) DO UPDATE SET target_type = excluded.target_type"
						" WHERE push_devices.user_id = excluded.user_id RETURNING id", user, target, type);
				if (registered.empty())
				{
					LOG_WARN << "FCM device registration conflict (HTTP 409)";
					co_return callback(response::new_error(drogon::k409Conflict, "DEVICE_IN_USE", "Device already registered"));
				}
				LOG_INFO << "FCM registered device=" << registered.front()["id"].as< std::int64_t >();
			}
			co_return callback(response::new_response());
		}
		catch (const drogon::orm::DrogonDbException&)
		{
			LOG_ERROR << "FCM device database update failed";
			co_return callback(response::new_error(code::k500_internal, "DB_ERROR", "Could not update device"));
		}
	}
}
