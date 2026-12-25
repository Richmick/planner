#include "database_utils.hpp"

#include <drogon/drogon_test.h>

using api::calendars::db::query;

DROGON_TEST(CalendarQuerySQLite)
{
	CHECK(query("UPDATE events SET global_scheduled = ?{json}, name = ? WHERE id = ?", false)
			== "UPDATE events SET global_scheduled = ?, name = ? WHERE id = ?");
}

DROGON_TEST(CalendarQueryPostgreSQL)
{
	CHECK(query("INSERT INTO events VALUES (?, ?{json}, ?, ?{json})", true)
			== "INSERT INTO events VALUES ($1, $2::jsonb, $3, $4::jsonb)");
	CHECK(query("SELECT ?{json}", true) == "SELECT $1::jsonb");
}
