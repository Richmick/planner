#include "notifications.hpp"

#include <http_utils.hpp>

void api::calendars::outbox_relay::initAndStart(const Json::Value& config)
{
	const Json::Value notifier = config["notifier"];
	retry_delay_ = float_minutes{config.get("retry_minutes", 5).asDouble()};
	send_timeout_ = float_seconds{config.get("send_timeout", 10).asDouble()};
	if (!std::isfinite(retry_delay_.count()) || retry_delay_.count() <= 0)
	{
		throw std::invalid_argument("Invalid outbox retry interval (minutes)");
	}
	if (notifier.isNull())
	{
		LOG_FATAL << "Outbox notifications delivery missing notifier URL - disable outbox";
		return;
	}
	if (!notifier.isObject()) throw std::invalid_argument("noifier expected to be an object");
	endpoint_ = notifier["endpoint"].asString();

	trantor::EventLoop* loop = drogon::app().getLoop();
	service_client_ = drogon::HttpClient::newHttpClient(notifier["host"].asString(), loop);
	db_ = drogon::app().getDbClient();
	loop->queueInLoop([this]{flush();});
	timer_ = loop->runEvery(retry_delay_, [this]{flush();});
}
void api::calendars::outbox_relay::shutdown()
{
	if (stopped_.test_and_set()) return;
	drogon::app().getLoop()->invalidateTimer(timer_);
}
coro::task< bool > api::calendars::outbox_relay::deliver(const std::string& id, const std::string& payload)
{
	api::request_t req = drogon::HttpRequest::newHttpRequest();
	req->setContentTypeCode(api::content::CT_APPLICATION_JSON);
	req->setMethod(drogon::Post);
	req->setBody(payload);
	req->setPath(endpoint_);
	req->setPathEncode(false);
	const api::response_t resp = co_await service_client_->sendRequestCoro(req, send_timeout_.count());
	if (!api::code::ok(resp->getStatusCode()))
	{
		LOG_WARN << "Outbox delivery " << id << " returned HTTP " << resp->getStatusCode();
		co_return false;
	}
	co_return true;
}

coro::detached_task api::calendars::outbox_relay::flush()
{
	if (started_.test_and_set() || stopped_.test()) co_return;
	try
	{
		while (!stopped_.test())
		{
			const drogon::orm::Result rows = co_await db_->execSqlCoro("SELECT id, payload FROM outbox_events ORDER BY id LIMIT 100");
			if (rows.empty()) break;

			bool delivered = false;
			for (const drogon::orm::Row& row: rows)
			{
				if (stopped_.test()) break;
				const auto id = row["id"].as< std::string >();
				delivered = co_await deliver(id, row["payload"].as< std::string >());
				if (!delivered) break;
				co_await db_->execSqlCoro("DELETE FROM outbox_events WHERE id = $1", id);
			}
			if (!delivered) break;
		}
	}
	catch (const drogon::orm::DrogonDbException& error)
	{
		LOG_ERROR << "Outbox database error: " << error.base().what();
	}
	catch (const std::exception& error)
	{
		LOG_WARN << "Outbox delivery failed: " << error.what();
	}
	started_.clear();
}
