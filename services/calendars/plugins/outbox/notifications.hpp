#pragma once

#include <atomic>
#include <http_utils.hpp>
#include <coro.hpp>

namespace api::calendars
{
	class outbox_relay final: public drogon::Plugin< outbox_relay >
	{
	public:
		void initAndStart(const Json::Value& config) override;
		void shutdown() override;

	private:
		drogon::HttpClientPtr service_client_;
		drogon::orm::DbClientPtr db_;
		std::string host_;
		std::string endpoint_;
		std::atomic_flag started_ = ATOMIC_FLAG_INIT;
		std::atomic_flag stopped_ = ATOMIC_FLAG_INIT;

		float_minutes retry_delay_ = {};
		float_seconds send_timeout_ = {};
		trantor::TimerId timer_{};

		coro::detached_task flush();
		coro::task< bool > deliver(const std::string& id, const std::string& payload);
	};
}
