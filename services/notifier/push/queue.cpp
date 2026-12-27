#include "queue.hpp"
#include "fcm.hpp"

#include <atomic>
#include <ctime>

namespace api::notifier
{
	namespace
	{
		Json::Value browser(Json::objectValue);

		Json::Value message_for(const drogon::orm::Row& row)
		{
			Json::Value message;
			message[row["target_type"].as< std::string >()] = row["target"].as< std::string >();
			message["data"]["notification_id"] = row["notification_id"].as< std::string >();
			message["notification"]["title"] = "Планер";
			message["notification"]["body"] = row["kind"].as< std::string >() == "access-request"
					? "Новый запрос доступа к календарю" : "Расписание изменилось";
			return message;
		}

		class dispatcher
		{
			fcm sender_;
			std::atomic_flag running_ = ATOMIC_FLAG_INIT;

			drogon::Task< result > deliver(const Json::Value& message)
			{
				try
				{
					co_return co_await sender_.send(message);
				}
				catch (const drogon::HttpException& error)
				{
					LOG_WARN << "FCM send connection failed: " << error.what();
					co_return result{delivery::retry};
				}
				catch (const std::exception&)
				{
					LOG_ERROR << "Unexpected FCM send failure";
					co_return result{delivery::retry};
				}
			}

			drogon::Task<> process(const drogon::orm::DbClientPtr& db, const drogon::orm::Row& row)
			{
				const auto notification = row["notification_id"].as< std::int64_t >();
				const auto device = row["device_id"].as< std::int64_t >();
				const auto attempts = row["attempts"].as< int >();
				const auto context = " notification=" + std::to_string(notification)
						+ " device=" + std::to_string(device) + " attempt=" + std::to_string(attempts + 1);
				const auto message = message_for(row);
				const auto response = co_await deliver(message);
				if (response.status == delivery::unregistered)
				{
					co_await db->execSqlCoro("DELETE FROM push_devices WHERE id = $1", device);
					LOG_WARN << "FCM HTTP 404 UNREGISTERED, removed device" << context;
				}
				else if (response.status == delivery::retry && attempts < 7)
				{
					const auto delay = std::max(response.retry_after, 10 << attempts);
					const auto next = static_cast< std::int64_t >(std::time(nullptr)) + delay;
					co_await db->execSqlCoro("UPDATE push_queue SET attempts = attempts + 1, next_attempt = $1"
							" WHERE notification_id = $2 AND device_id = $3", next, notification, device);
					LOG_WARN << "FCM retry scheduled in " << delay << "s" << context;
				}
				else
				{
					if (response.status == delivery::sent)
					{
						LOG_INFO << "FCM accepted message (HTTP 200)" << context;
					}
					else if (response.status == delivery::rejected)
						LOG_WARN << "FCM rejected message (HTTP 400), dropping push" << context;
					else
						LOG_ERROR << "FCM retry limit reached, dropping push" << context;
					co_await db->execSqlCoro("DELETE FROM push_queue WHERE notification_id = $1 AND device_id = $2",
							notification, device);
				}
			}

		public:
			explicit dispatcher(int port): sender_(port) {}
			const std::string& project() const { return sender_.project(); }

			static drogon::AsyncTask flush(std::shared_ptr< dispatcher > self)
			{
				if (self->running_.test_and_set()) co_return;
				try
				{
					const auto db = drogon::app().getDbClient();
					for (int i = 0; i < 50; ++i)
					{
						const auto rows = co_await db->execSqlCoro(
								"SELECT q.*, d.target, d.target_type, n.kind FROM push_queue q"
								" JOIN push_devices d ON d.id = q.device_id"
								" JOIN notifications n ON n.id = q.notification_id AND d.user_id = n.recipient_id"
								" WHERE q.next_attempt <= $1 ORDER BY q.next_attempt, q.notification_id LIMIT 1",
								static_cast< std::int64_t >(std::time(nullptr)));
						if (rows.empty()) break;
						co_await self->process(db, rows.front());
					}
				}
				catch (const std::exception&)
				{
					LOG_ERROR << "FCM queue processing failed, will check again on next tick";
				}
				self->running_.clear();
			}
		};
	}

	const Json::Value& web_config()
	{
		return browser;
	}

	bool push_enabled()
	{
		return browser.isMember("projectId");
	}

	void init_push()
	{
		const auto& config = drogon::app().getCustomConfig()["fcm"];
		if (!config.isNull() && !config.isObject())
			throw std::runtime_error("custom_config.fcm must be an object");
		if (!config.isMember("enabled"))
		{
			LOG_WARN << "FCM not configured: missing custom_config.fcm.enabled, inbox only";
			return;
		}
		if (!config["enabled"].isBool())
			throw std::runtime_error("custom_config.fcm.enabled must be a boolean");
		if (!config["enabled"].asBool())
		{
			LOG_INFO << "FCM disabled (custom_config.fcm.enabled=false), inbox only";
			return;
		}

		const int port = config.get("emulator_port", 0).asInt();
		auto sender = std::make_shared< dispatcher >(port);
		const auto db = drogon::app().getDbClient();
		if (db->type() == drogon::orm::ClientType::Sqlite3)
			db->execSqlSync("PRAGMA foreign_keys = ON");
		db->execSqlSync("SELECT q.notification_id FROM push_queue q"
				" JOIN push_devices d ON d.id = q.device_id LIMIT 0");
		browser["projectId"] = sender->project();
		const auto& web = config["web"];
		if (!web.isNull() && !web.isObject())
			throw std::runtime_error("custom_config.fcm.web must be an object");
		std::string missing;
		for (const auto* key: {"apiKey", "messagingSenderId", "appId", "vapidKey"})
		{
			browser[key] = web[key].isString() ? web[key].asString() : "";
			if (browser[key].asString().empty()) missing += std::string(" ") + key;
		}
		if (!missing.empty())
			LOG_WARN << "FCM browser registration unavailable, missing custom_config.fcm.web fields:" << missing;

		drogon::app().getLoop()->runEvery(1.0, [sender] { dispatcher::flush(sender); });
		LOG_INFO << "FCM dispatcher started, endpoint=" << (port ? "emulator" : "Google")
				<< " project=" << sender->project() << ", OAuth requested on first send";
	}
}
