#include "model.hpp"

std::chrono::local_days api::calendars::ruz::floor_date(std::chrono::sys_seconds time, const std::chrono::time_zone& zone)
{
	return std::chrono::floor< std::chrono::days >(zone.to_local(time));
}
bool api::calendars::ruz::is_temporary_failure(drogon::ReqResult code)
{
	return (code == drogon::ReqResult::Timeout) || (code == drogon::ReqResult::NetworkFailure)
			|| (code == drogon::ReqResult::BadResponse);
}
