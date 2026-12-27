#include "poller.hpp"

void api::calendars::ruz::poller::schedule_next_static_sync(std::chrono::hours hour)
{
	const std::chrono::time_point now = std::chrono::floor< std::chrono::seconds >(std::chrono::system_clock::now());
	const auto local_now = ruz_server_timezone_->to_local(now);
	auto next = std::chrono::floor< std::chrono::days >(local_now) + hour;
	if (next <= local_now) next += std::chrono::days{1};
	const auto next_time = ruz_server_timezone_->to_sys(next, std::chrono::choose::earliest);
	static_timers_[hour] = loop_->runAfter(float_seconds{next_time - now}.count(),
				[this, hour]()
				{
					if (!stopped_.test())
					{
						schedule_next_static_sync(hour);
						sync_all();
					}
				});
}
coro::task< std::vector< api::calendars::ruz::calendar > > api::calendars::ruz::poller::load_calendars()
{
	const drogon::orm::Result rows = co_await db_->execSqlCoro("SELECT id, external_id"
				" FROM calendars WHERE type_id = 'ruz' ORDER BY id");
	std::vector< calendar > result;
	for (const drogon::orm::Row& row: rows)
	{
		const std::int64_t id = row["id"].as< std::int64_t >();
		const std::string external_id = row["external_id"].as< std::string >();
		std::int64_t group = 0;
		const char* const end = external_id.c_str() + external_id.size();
		const std::from_chars_result parsed = std::from_chars(external_id.c_str(), end, group);
		if ((parsed.ec == std::errc{}) && (parsed.ptr == end) && (group > 0))
		{
			result.push_back({id, group});
		}
		else
		{
			LOG_WARN << "Invalid RUZ group ID in calendar (DB data): " << id;
		}
	}
	co_return result;
}

void api::calendars::ruz::poller::schedule_lessons(calendar target, date_range range, const std::vector< schedule_entry >& entries)
{
	std::set< lesson_refresh_task > wanted;
	const auto now = std::chrono::utc_clock::now();
	for (const schedule_entry& lesson: entries)
	{
		for (const std::chrono::seconds offset: pre_lesson_offsets_)
		{
			const std::chrono::utc_seconds time = lesson.start - offset;
			if (time > now)
			{
				wanted.insert(lesson_refresh_task{target,
								floor_date(std::chrono::utc_clock::to_sys(lesson.start), *ruz_server_timezone_),
								std::chrono::utc_clock::to_sys(time)});
			}
		}
	}
	for (auto timer_p = lesson_timers_.begin(); timer_p != lesson_timers_.end(); )
	{
		const lesson_refresh_task& key = timer_p->first;
		if ((key.target == target) && (key.related_date >= range.from) && (key.related_date < range.to) && !wanted.contains(key))
		{
			loop_->invalidateTimer(timer_p->second);
			timer_p = lesson_timers_.erase(timer_p);
		}
		else
		{
			++timer_p;
		}
	}
	for (const lesson_refresh_task& key: wanted)
	{
		if (!lesson_timers_.contains(key))
			lesson_timers_[key] = loop_->runAfter(float_seconds{key.scheduled_time - std::chrono::system_clock::now()}.count(),
						[this, key]{ refresh_lesson(key); });
	}
}

void api::calendars::ruz::poller::refresh_lesson(lesson_refresh_task key)
{
	if (lesson_timers_.erase(key) != 0)
		enqueue(key.target, {key.related_date, key.related_date + std::chrono::days{1}});
}
