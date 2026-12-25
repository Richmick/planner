#include <plugins/ruz/poller.hpp>

#include <drogon/drogon_test.h>
#include <stdexcept>

using namespace api::calendars::ruz;
using namespace std::chrono;

namespace
{
	constexpr date_range range{local_days{2030y / January / 2}, local_days{2030y / January / 4}};

	Json::Value lesson()
	{
		Json::Value item;
		item["id"] = 42;
		item["subject"] = "Algebra";
		item["time_start"] = "09:00";
		item["time_end"] = "10:30:15";
		return item;
	}

	Json::Value schedule()
	{
		Json::Value payload;
		auto& day = payload["days"][0];
		day["date"] = "2030-01-02";
		day["lessons"].append(lesson());
		return payload;
	}
}

DROGON_TEST(MoscowLessonTimes)
{
	const auto entries = api::calendars::ruz::parse_week(schedule(), *locate_zone("Europe/Moscow"), range);
	REQUIRE(entries.size() == 1);
	CHECK(entries.front().name == "Algebra");
	CHECK(format_utc(entries.front().start) == "2030-01-02T06:00:00Z");
	CHECK(format_utc(entries.front().end) == "2030-01-02T07:30:15Z");
}

DROGON_TEST(ScheduleExcludesEndDate)
{
	auto payload = schedule();
	const auto day = payload["days"][0];
	for (const char* date: {"2030-01-01", "2030-01-03", "2030-01-04"})
		payload["days"].append(day)["date"] = date;
	const auto entries = api::calendars::ruz::parse_week(payload, *locate_zone("UTC"), range);
	REQUIRE(entries.size() == 2);
	CHECK(entries[0].external_id != entries[1].external_id);
	for (const auto& entry: entries)
	{
		const auto date = entry.source["date"].asString();
		CHECK((date == "2030-01-02" || date == "2030-01-03"));
	}
}

DROGON_TEST(DuplicateLessonsAndDistinctRooms)
{
	auto payload = schedule();
	auto& lessons = payload["days"][0]["lessons"];
	lessons.append(lesson());
	lessons.append(lesson())["room"] = "B";
	const auto& zone = *locate_zone("UTC");
	const auto entries = api::calendars::ruz::parse_week(payload, zone, range);
	REQUIRE(entries.size() == 2);
	CHECK(entries[0].external_id != entries[1].external_id);
	std::swap(lessons[0], lessons[2]);
	const auto reordered = api::calendars::ruz::parse_week(payload, zone, range);
	REQUIRE(reordered.size() == 2);
	for (std::size_t index = 0; index < entries.size(); ++index)
	{
		CHECK(entries[index].external_id == reordered[index].external_id);
		CHECK(entries[index].source == reordered[index].source);
	}
}

DROGON_TEST(LessonIdentitySurvivesTimeAndGroupOrderChanges)
{
	auto payload = schedule();
	auto& item = payload["days"][0]["lessons"][0];
	item["groups"][0]["id"] = 12;
	item["groups"][1]["id"] = 34;
	const auto& zone = *locate_zone("UTC");
	const auto original = api::calendars::ruz::parse_week(payload, zone, range);
	REQUIRE(original.size() == 1);
	item["time_start"] = "09:15";
	std::swap(item["groups"][0], item["groups"][1]);
	const auto updated = api::calendars::ruz::parse_week(payload, zone, range);
	REQUIRE(updated.size() == 1);
	CHECK(original.front().external_id == updated.front().external_id);
	CHECK(legacy_external_id(original.front().source) == updated.front().external_id);
}

DROGON_TEST(RejectInvalidSchedule)
{
	const auto& zone = *locate_zone("UTC");
	CHECK_THROWS_AS(api::calendars::ruz::parse_week(Json::Value{}, zone, range), std::runtime_error);
	auto payload = schedule();
	auto& item = payload["days"][0]["lessons"][0];
	for (const char* end: {"09:00", "08:59", "10:30junk"})
	{
		item["time_end"] = end;
		CHECK_THROWS_AS(api::calendars::ruz::parse_week(payload, zone, range), std::runtime_error);
	}
	item["time_end"] = "11:00";
	item["subject"] = "";
	CHECK_THROWS_AS(api::calendars::ruz::parse_week(payload, zone, range), std::runtime_error);
}

int main(int argc, char** argv)
{
	return drogon::test::run(argc, argv);
}
