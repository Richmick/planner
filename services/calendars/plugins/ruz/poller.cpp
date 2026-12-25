#include "poller.hpp"

api::calendars::ruz::poller* api::calendars::ruz::poller::instance_ = nullptr;

api::calendars::ruz::poller& api::calendars::ruz::poller::instance()
{
	return *instance_;
}

void api::calendars::ruz::poller::initAndStart(const Json::Value& cfg)
{
	instance_ = this;

	ruz_server_timezone_ = std::chrono::locate_zone(cfg.get("host_timezone", "Europe/Moscow").asString());
	retry_interval_ = std::chrono::seconds{cfg.get("retry_interval_seconds", 30).as< std::chrono::seconds::rep >()};

	// Synchronization restrictions
	const Json::Value& sync_cfg = cfg["sync"];
	bool sync_on_startup = true;
	if (!sync_cfg.isNull())
	{
		if (!sync_cfg.isObject()) throw std::invalid_argument("sync configuration must be an object");
		sync_on_startup = sync_cfg.get("on_startup", true).as< bool >();
		sync_all_days_before_ = std::chrono::days{sync_cfg.get("days_before", 1).as< std::chrono::days::rep >()};
		sync_all_days_after_ = std::chrono::days{sync_cfg.get("days_after", 7).as< std::chrono::days::rep >()};
		const Json::Value& static_sync_points = cfg["static"];
		const Json::Value& pre_lesson_sync_points = cfg["pre_lesson"];
		if (!static_sync_points.isNull())
		{
			if (!static_sync_points.isObject())
			{
				throw std::invalid_argument("sync.static configuration must be an object (or null)");
			}
			for (const Json::Value& value: static_sync_points)
			{
				std::chrono::hours hour{value.as< int >()};
				if ((hour.count() < 0) || (hour.count() > 23))
					throw std::invalid_argument("sync.static must contain valid hours (0-23)");
				static_timers_.try_emplace(hour);
			}
		}
		if (!pre_lesson_sync_points.isNull())
		{
			if (!pre_lesson_sync_points.isObject())
			{
				throw std::invalid_argument("sync.pre_lesson configuration must be an object (or null)");
			}
			for (const Json::Value& value: pre_lesson_sync_points)
			{
				float_hours offset{value.as< double >()};
				pre_lesson_offsets_.insert(std::chrono::round< std::chrono::seconds >(offset));
			}
		}
	}
	loop_ = drogon::app().getLoop();
	db_ = drogon::app().getDbClient();

	client_.client = drogon::HttpClient::newHttpClient(cfg.get("host", "https://ruz.spbstu.ru").asString(), loop_);
	client_.interval = std::chrono::duration_cast< client_settings::clock::duration >(
				float_seconds{cfg.get("min_request_interval_seconds", 1.0).as< double >()});
	client_.timeout = float_seconds{cfg.get("request_timeout_seconds", 10.0).as< double >()};
	client_.retry_interval = retry_interval_;

	for (const auto& [hour, timer]: static_timers_)
	{
		schedule_next_static_sync(hour);
	}
	if (sync_on_startup)
	{
		loop_->queueInLoop([this]{ sync_all(); });
	}
}

void api::calendars::ruz::poller::shutdown()
{
	if (stopped_.test_and_set()) return;
	for (const auto& [hour, timer]: static_timers_)
	{
		loop_->invalidateTimer(timer);
	}
	for (const auto& [key, timer]: lesson_timers_)
	{
		loop_->invalidateTimer(timer);
	}
}
