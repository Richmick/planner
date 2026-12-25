#pragma once

#include <http_utils.hpp>
#include <coro.hpp>
#include "model.hpp"

namespace api::calendars::ruz
{
	using sync_job = std::pair< calendar, date_range >;
	struct lesson_refresh_task
	{
		calendar target;
		std::chrono::local_days related_date;
		std::chrono::sys_seconds scheduled_time;
		friend auto operator<=>(const lesson_refresh_task&, const lesson_refresh_task&) = default;
	};
	struct client_settings
	{
		using clock = std::chrono::steady_clock;

		drogon::HttpClientPtr client;
		drogon::Mutex request_mutex;
		clock::time_point next_request;
		clock::time_point retry_after;
		clock::duration interval;
		clock::duration retry_interval;
		float_seconds timeout{0};

		api::request_t new_api_request();
	};
	class poller final: public drogon::Plugin< poller >
	{
	public:
		void initAndStart(const Json::Value& config) override;
		void shutdown() override;
		void sync_calendar(calendar target);
		coro::task< std::optional< std::int64_t > > resolve_group(std::string name);

		static poller& instance();

	private:
		static poller* instance_;

		trantor::EventLoop* loop_ = nullptr;
		const std::chrono::time_zone* ruz_server_timezone_ = nullptr;
		drogon::orm::DbClientPtr db_;

		client_settings client_;
		std::chrono::days sync_all_days_before_{0}, sync_all_days_after_{0};
		std::chrono::seconds retry_interval_;
		std::map< std::chrono::hours, trantor::TimerId > static_timers_;
		std::set< std::chrono::seconds > pre_lesson_offsets_;
		std::map< lesson_refresh_task, trantor::TimerId > lesson_timers_;

		/// Poller queue
		std::deque< sync_job > queue_;
		std::set< sync_job > pending_;
		std::mutex queue_mutex_;
		coro::mutex poll_mutex_;

		/// Plugin stop request
		std::atomic_flag stopped_ = ATOMIC_FLAG_INIT;
		/// Database calendars list is loading now
		std::atomic_flag loading_ = ATOMIC_FLAG_INIT;
		/// Ruz queue consuming task is running
		std::atomic_flag draining_queue_ = ATOMIC_FLAG_INIT;

		void schedule_next_static_sync(std::chrono::hours hour);
		void schedule_lessons(calendar target, date_range range, const std::vector< schedule_entry >& entries);
		void refresh_lesson(lesson_refresh_task key);
		coro::task<> refresh(sync_job job);

		coro::task< std::vector< calendar > > load_calendars();
		std::chrono::local_days today();

		coro::detached_task sync_all();
		void enqueue(calendar target, date_range range);
		coro::detached_task drain_queue();
		coro::task< std::vector< schedule_entry > > fetch_period(std::int64_t group_id, date_range range);
		coro::task< std::shared_ptr< Json::Value > > fetch(api::request_t req, std::size_t attempts = 2);
		coro::task< std::vector< schedule_entry > > fetch_week(std::int64_t group_id, std::chrono::local_days monday);

		std::vector< schedule_entry > parse_week(const Json::Value& payload, date_range range);

		coro::task< bool > persist(calendar target, date_range range, const std::vector< schedule_entry >& entries);
	};
	std::vector< schedule_entry > parse_week(const Json::Value& payload,
				const std::chrono::time_zone& zone, date_range range);
}
