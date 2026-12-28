#include "calendars_ctrl.hpp"

#include "calendar_read_access.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <sstream>

namespace api::calendars
{
	namespace
	{
		struct event_period
		{
			std::int64_t start;
			std::int64_t end;
		};

		std::optional< std::chrono::local_days > parse_date(std::string_view date)
		{
			if (date.size() != 10 || date[4] != '-' || date[7] != '-') return std::nullopt;
			const auto is_digit = [](char c) { return '0' <= c && c <= '9'; };
			if (!std::ranges::all_of(date.substr(0, 4), is_digit)
						|| !std::ranges::all_of(date.substr(5, 2), is_digit)
						|| !std::ranges::all_of(date.substr(8, 2), is_digit))
				return std::nullopt;
			std::istringstream input{std::string(date)};
			std::chrono::year_month_day parsed;
			std::chrono::from_stream(input, "%F", parsed);
			if (input.fail() || !parsed.ok()) return std::nullopt;
			return std::chrono::local_days(parsed);
		}

		constexpr char can_write[] =
				"(c.owner_id = s.user_id OR (c.visibility = 'protected' AND EXISTS ("
				" SELECT 1 FROM calendar_access a WHERE a.calendar_id = c.id"
				" AND a.user_id = s.user_id AND a.access IN ('w', 's'))))";

		std::string event_query(bool active_only)
		{
			const bool postgres = drogon::app().getDbClient()->type() == drogon::orm::ClientType::PostgreSQL;
			std::string sql =
					"WITH visible_events AS ("
					" SELECT e.id AS event_id, e.calendar_id, c.type_id AS source_type, e.name, ";
			sql += postgres
					? "to_char(e.start_after AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"') AS start_after,"
					  " to_char(e.finish_before AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"') AS finish_before, "
					: "strftime('%Y-%m-%dT%H:%M:%fZ', e.start_after) AS start_after,"
					  " strftime('%Y-%m-%dT%H:%M:%fZ', e.finish_before) AS finish_before, ";
			sql += can_write;
			sql += " AS can_delete, o.global_transform, "
					" CASE WHEN c.type_id = '@tasks' THEN e.external_id END AS client_id,"
					" COALESCE(o.local_scheduled, e.global_scheduled) AS effective_scheduled,"
					" o.confirmed, COALESCE(o.finished, e.finished, FALSE) AS is_finished,"
					" COALESCE(o.success, FALSE) AS is_success,"
					" COALESCE(o.dependencies, e.base_dependencies) AS effective_dependencies,"
					" COALESCE(o.restrictions, e.base_restrictions) AS effective_restrictions,"
					" e.overlap, e.interruptible, e.version"
					" FROM events e JOIN calendars c ON c.id = e.calendar_id"
					" JOIN subscriptions s ON s.calendar_id = e.calendar_id"
					" LEFT JOIN event_overrides o ON o.event_id = e.id AND o.user_id = s.user_id"
					" WHERE s.user_id = $1";
			sql += subscribed_calendar_read_access;
			sql += ") SELECT * FROM visible_events";
			if (active_only)
			{
				sql += " WHERE is_finished = FALSE";
			}
			else
			{
				sql += postgres
						? " WHERE EXISTS (SELECT 1 FROM jsonb_array_elements(effective_scheduled) slot"
						  " WHERE (slot->>'start')::timestamptz < to_timestamp(CAST($2 AS BIGINT))"
						  " AND (slot->>'end')::timestamptz >= to_timestamp(CAST($3 AS BIGINT)))"
						: " WHERE EXISTS (SELECT 1 FROM json_each(effective_scheduled) slot"
						  " WHERE unixepoch(slot.value ->> 'start') < $4"
						  " AND unixepoch(slot.value ->> 'end') >= $5)";
			}
			sql += postgres
					? " ORDER BY (effective_scheduled->0->>'start')::timestamptz NULLS LAST, event_id"
					: " ORDER BY unixepoch(effective_scheduled ->> '$[0].start') NULLS LAST, event_id";
			return sql;
		}

		event_period utc_period(std::chrono::local_days from, std::chrono::local_days to)
		{
			const auto* zone = std::chrono::locate_zone("Europe/Moscow");
			const auto start = zone->to_sys(from, std::chrono::choose::earliest);
			const auto end = zone->to_sys(to + std::chrono::days(1), std::chrono::choose::earliest);
			return {start.time_since_epoch().count(), end.time_since_epoch().count()};
		}
	}

	api::response_t calendars_ctrl::events_response(const drogon::orm::Result& rows)
	{
		Json::Value events(Json::arrayValue);
		for (const auto& row: rows)
		{
			Json::Value event;
			event["event_id"] = row["event_id"].as< std::int64_t >();
			event["calendar_id"] = row["calendar_id"].as< std::int64_t >();
			event["source_type"] = row["source_type"].as< std::string >();
			event["name"] = row["name"].as< std::string >();
			event["can_delete"] = !row["can_delete"].isNull() && row["can_delete"].as< bool >();
			for (const char* field: {"start_after", "finish_before"})
				if (!row[field].isNull()) event[field] = row[field].as< std::string >();
			event["scheduled"] = field_json(row, "effective_scheduled");
			if (!row["client_id"].isNull()) event["client_id"] = row["client_id"].as< std::string >();
			const auto transform = field_json(row, "global_transform");
			if (transform.isObject() && transform.isMember("planner")) event["planner"] = transform["planner"];
			event["confirmed"] = field_json(row, "confirmed");
			event["finished"] = row["is_finished"].as< bool >();
			event["success"] = row["is_success"].as< bool >();
			event["dependencies"] = field_json(row, "effective_dependencies");
			event["restrictions"] = field_json(row, "effective_restrictions");
			event["overlap"] = row["overlap"].as< std::string >();
			event["interruptible"] = row["interruptible"].as< bool >();
			event["version"] = row["version"].as< int >();
			events.append(std::move(event));
		}
		return api::response::new_json(std::move(events));
	}

	drogon::Task<> calendars_ctrl::delete_event(api::request_t request, api::response_callback callback,
			std::string event_id)
	{
		const auto user = parse_id(request->getHeader("user-id"));
		if (user == -1) co_return callback(resp.k401_unauthorized);
		const auto id = parse_id(event_id);
		if (id == -1) co_return callback(resp.k404_not_found);

		try
		{
			const std::string actor = " FROM calendars c CROSS JOIN (SELECT CAST($1 AS BIGINT) AS user_id) s";
			const std::string remove = "DELETE FROM events WHERE EXISTS (SELECT 1" + actor
					+ " WHERE c.id = events.calendar_id AND " + can_write + ") AND id = $2";
			auto client = drogon::app().getDbClient();
			const auto result = co_await client->execSqlCoro(remove, user, id);
			if (result.affectedRows())
				co_return callback(api::response::new_response(drogon::k204NoContent));

			const auto visible = co_await client->execSqlCoro("SELECT 1" + actor
					+ " JOIN events e ON e.calendar_id = c.id WHERE e.id = $2" + subscribed_calendar_read_access,
					user, id);
			co_return callback(visible.empty() ? resp.k404_not_found : resp.k403_forbidden);
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
	}

	drogon::Task<> calendars_ctrl::get_events(api::request_t request, api::response_callback callback)
	{
		const std::int64_t user_id = parse_id(request->getHeader("user-id"));
		if (user_id == -1) co_return callback(resp.k401_unauthorized);
		const std::string& from = request->getParameter("from");
		const std::string& to = request->getParameter("to");
		const auto first = parse_date(from.empty() ? request->getParameter("date_from") : from);
		const auto last = parse_date(to.empty() ? request->getParameter("date_to") : to);
		if (!first || !last || *first > *last) co_return callback(resp.k400_invalid_dates);

		try
		{
			const event_period range = utc_period(*first, *last);
			const auto rows = co_await drogon::app().getDbClient()->execSqlCoro(
					event_query(false), user_id, range.end, range.start);
			co_return callback(events_response(rows));
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
		catch (const std::exception& error)
		{
			co_return callback(database_error(error));
		}
	}

	drogon::Task<> calendars_ctrl::get_active_events(api::request_t request, api::response_callback callback)
	{
		const std::int64_t user_id = parse_id(request->getHeader("user-id"));
		if (user_id == -1) co_return callback(resp.k401_unauthorized);
		try
		{
			const auto rows = co_await drogon::app().getDbClient()->execSqlCoro(event_query(true), user_id);
			co_return callback(events_response(rows));
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
	}
}
