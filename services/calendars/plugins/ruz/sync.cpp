#include "poller.hpp"

#include <iterator>

std::chrono::local_days api::calendars::ruz::poller::today()
{
	std::chrono::local_days today =
			std::chrono::floor< std::chrono::days >(ruz_server_timezone_
				->to_local(std::chrono::system_clock::now()));
	if (ruz_server_timezone_->to_sys(today) + std::chrono::days{1} <= std::chrono::system_clock::now())
	{
		today += std::chrono::days{1};
	}
	return today;
}

coro::detached_task api::calendars::ruz::poller::sync_all()
{
	if (stopped_.test() || loading_.test_and_set()) co_return;
	std::chrono::local_days today = poller::today();
	if (ruz_server_timezone_->to_sys(today) + std::chrono::days{1} <= std::chrono::system_clock::now())
	{
		today += std::chrono::days{1};
	}
	for (int attempt = 0; attempt < 2 && !stopped_.test(); ++attempt)
	{
		try
		{
			const std::vector calendars = co_await load_calendars();
			for (const calendar& target: calendars)
			{
				enqueue(target, {today - sync_all_days_before_, today + sync_all_days_after_});
			}
			break;
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			LOG_ERROR << "Failed to load ruz subs list from DB: " << error.base().what();
		}
		catch (const std::exception& error)
		{
			LOG_ERROR << "Failed to load ruz subs list: " << error.what();
		}
		if (attempt == 0 && !stopped_.test())
		{
			co_await coro::sleep(loop_, retry_interval_);
		}
	}
	loading_.clear();
}
void api::calendars::ruz::poller::sync_calendar(calendar target)
{
	std::chrono::local_days today = poller::today();
	enqueue(target, {today - sync_all_days_before_, today + sync_all_days_after_});
}

void api::calendars::ruz::poller::enqueue(calendar target, date_range range)
{
	{
		std::scoped_lock lock{queue_mutex_};
		if (stopped_.test() || !pending_.insert({target, range}).second) return;
		queue_.push_back({target, range});
	}
	if (!draining_queue_.test()) drain_queue();
}

coro::detached_task api::calendars::ruz::poller::drain_queue()
{
	if (draining_queue_.test_and_set()) co_return;
	while (!stopped_.test() && !queue_.empty())
	{
		sync_job job;
		{
			std::scoped_lock lock{queue_mutex_};
			job = queue_.front();
			queue_.pop_front();
		}
		try
		{
			const std::vector entries = co_await fetch_period(job.first.group_id, job.second);
			if (co_await persist(job.first, job.second, entries) && !stopped_.test())
			{
				schedule_lessons(job.first, job.second, entries);
			}
		}
		catch (const std::exception& error)
		{
			LOG_WARN << "Failed to fetch calendar " << job.first.id
					<< " from ruz (group #" << job.first.group_id << "): " << error.what();
		}
		pending_.erase(job);
	}
	draining_queue_.clear();
}

drogon::Task< std::vector< api::calendars::ruz::schedule_entry > >
		api::calendars::ruz::poller::fetch_period(std::int64_t group_id, date_range range)
{
	std::vector< schedule_entry > result;
	while (range.from < range.to)
	{
		const std::chrono::local_days monday = range.from - (std::chrono::weekday{range.from} - std::chrono::Monday);
		const std::chrono::local_days end = std::min(monday + std::chrono::weeks{1}, range.to);
		std::vector entries = co_await fetch_week(group_id, {range.from, end});
		result.insert(result.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
		range.from = end;
	}
	co_return result;
}

coro::task< std::vector< api::calendars::ruz::schedule_entry > >
		api::calendars::ruz::poller::fetch_week(std::int64_t group_id, date_range range)
{
	LOG_INFO << "fetch ruz: calendar " << group_id << ", day " << format_date(range.from);
	api::request_t req = client_.new_api_request();
	req->setPath("/api/v1/ruz/scheduler/" + std::to_string(group_id));
	req->setParameter("date", format_date(range.from));
	std::shared_ptr payload = co_await fetch(req);
	co_return parse_week(*payload, range);
}

coro::task< std::optional< std::int64_t > > api::calendars::ruz::poller::resolve_group(std::string name)
{
	LOG_INFO << "fetch ruz group resolve: " << name;
	api::request_t req = client_.new_api_request();
	req->setPath("/api/v1/ruz/search/groups");
	req->setParameter("q", name);
	// A background retry interval exceeds the Gateway timeout for a subscription.
	std::shared_ptr payload = co_await fetch(req, 1);

	const Json::Value& groups = payload->operator[]("groups");
	if (!payload->isObject() || !groups.isArray())
	{
		throw std::runtime_error("RUZ search response is missing the groups array");
	}
	for (const Json::Value& group: groups)
	{
		if (!group.isObject() || !group["name"].isString() || group["name"].asString() != name)
		{
			continue;
		}
		const Json::Value& id = group["id"];
		if (id.is< std::int64_t >()) co_return id.as< std::int64_t >();
		if (id.isString()) co_return std::stoll(id.asString());
		throw std::runtime_error("RUZ returned a group without a valid ID");
	}
	co_return std::nullopt;
}
