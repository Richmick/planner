#pragma once

#include <cstdint>

#include <drogon/drogon.h>
#include <coro.hpp>

namespace api::calendars::ruz
{
	/// Ruz from-to requested range
	struct date_range
	{
		std::chrono::local_days from;
		std::chrono::local_days to;
		friend auto operator<=>(const date_range&, const date_range&) = default;
	};

	struct schedule_entry
	{
		std::string external_id;
		std::string name;
		std::chrono::utc_seconds start;
		std::chrono::utc_seconds end;
		Json::Value source;
	};
	/// Calendar db_id <-> ruz_group_id mapping
	struct calendar
	{
		std::int64_t id;
		std::int64_t group_id;
		friend std::strong_ordering operator<=>(const calendar&, const calendar&) = default;
	};
	
	std::chrono::local_days floor_date(std::chrono::sys_seconds time, const std::chrono::time_zone& zone);
	bool is_temporary_failure(drogon::ReqResult code);

	std::string format_date(std::chrono::local_days date);
	std::string format_utc(std::chrono::utc_seconds time);
	std::string legacy_external_id(const Json::Value& source);

	std::string identity(const std::string& date, const Json::Value& lesson);
}
