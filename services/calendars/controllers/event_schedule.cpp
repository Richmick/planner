#include "calendars_ctrl.hpp"
#include "calendar_read_access.hpp"

#include <algorithm>
#include <chrono>
#include <coro.hpp>
#include <map>
#include <optional>
#include <sstream>

namespace api::calendars
{
	namespace
	{
		using instant = std::chrono::sys_time< std::chrono::milliseconds >;

		std::optional< instant > timestamp(const Json::Value& value)
		{
			if (!value.isString()) return {};
			const auto text = value.asString();
			if (text.size() != 24 || text.starts_with("0000")) return {};
			std::istringstream input(text);
			instant time;
			std::chrono::from_stream(input, "%FT%TZ", time);
			if (input.fail() || std::format("{:%FT%TZ}", time) != text) return {};
			return time;
		}

		instant bound(const drogon::orm::Row& row, const char* field, instant fallback)
		{
			if (row[field].isNull()) return fallback;
			return instant{std::chrono::milliseconds{row[field].as< std::int64_t >()}};
		}

		bool schedule_slot(const Json::Value& slot, const drogon::orm::Row& row, Json::Value& scheduled)
		{
			if (!slot.isObject() || !slot["minutes"].isInt() || !slot["fixed"].isBool()
					|| !slot.isMember("start")) return false;
			const auto duration = std::chrono::minutes{slot["minutes"].asInt()};
			if (duration.count() < 1) return false;
			auto from = bound(row, "earliest", instant{std::chrono::sys_days{std::chrono::year{1}/1/1}});
			auto to = bound(row, "latest", instant{std::chrono::sys_days{std::chrono::year{10000}/1/1}}
					- std::chrono::milliseconds{1});
			if (!slot["after"].isNull())
			{
				const auto after = timestamp(slot["after"]);
				if (!after) return false;
				from = std::max(from, *after);
			}
			if (!slot["before"].isNull())
			{
				const auto before = timestamp(slot["before"]);
				if (!before) return false;
				to = std::min(to, *before);
			}
			if (from + duration > to) return false;
			if (slot["start"].isNull()) return !slot["fixed"].asBool();
			const auto start = timestamp(slot["start"]);
			if (!start || *start < from || *start + duration > to) return false;
			Json::Value interval;
			interval["start"] = slot["start"];
			interval["end"] = std::format("{:%FT%TZ}", *start + duration);
			scheduled.append(std::move(interval));
			return true;
		}

		std::string event_sql(bool postgres)
		{
			std::string query = "SELECT e.version, o.global_transform, COALESCE(o.finished, e.finished) AS finished,"
					" COALESCE(o.restrictions, e.base_restrictions) AS restrictions, ";
			query += postgres
					? "jsonb_array_length(e.global_scheduled) AS slots,"
					  " CAST(EXTRACT(EPOCH FROM e.start_after)*1000 AS BIGINT) AS earliest,"
					  " CAST(EXTRACT(EPOCH FROM e.finish_before)*1000 AS BIGINT) AS latest"
					: "json_array_length(e.global_scheduled) AS slots,"
					  " unixepoch(e.start_after)*1000 AS earliest, unixepoch(e.finish_before)*1000 AS latest";
			query += " FROM events e JOIN calendars c ON c.id = e.calendar_id"
					" JOIN subscriptions s ON s.calendar_id = e.calendar_id"
					" LEFT JOIN event_overrides o ON o.event_id = e.id AND o.user_id = s.user_id"
					" WHERE e.id = $1 AND s.user_id = $2";
			query += subscribed_calendar_read_access;
			if (postgres) query += " FOR UPDATE OF e";
			return query;
		}

		std::string override_sql(bool postgres)
		{
			return std::format("INSERT INTO event_overrides (event_id, user_id, local_scheduled, global_transform)"
					" VALUES ($1, $2, $3{0}, $4{0}) ON CONFLICT (event_id, user_id) DO UPDATE SET"
					" local_scheduled = excluded.local_scheduled, global_transform = excluded.global_transform,"
					" updated_at = CURRENT_TIMESTAMP"
					" WHERE COALESCE(CAST(event_overrides.global_transform->'planner'->>'revision' AS BIGINT), 0) = $5",
					postgres ? "::jsonb" : "");
		}
	}

	drogon::Task<> calendars_ctrl::save_schedule(api::request_t request, api::response_callback callback)
	{
		const auto user = parse_id(request->getHeader("user-id"));
		if (user == -1) co_return callback(resp.k401_unauthorized);
		const auto& body = request->getJsonObject();
		if (!body || !body->isObject() || !(*body)["events"].isArray() || (*body)["events"].empty())
			co_return callback(resp.k400_invalid_body);
		if (parse_json_id((*body)["user_id"]) != user) co_return callback(resp.k403_forbidden);

		// Acquire row locks in the same order for overlapping selections.
		std::map< std::int64_t, const Json::Value* > changes;
		for (const auto& event: (*body)["events"])
		{
			if (!event.isObject() || !event["slots"].isArray() || !event["version"].isInt()
					|| !event["revision"].isUInt()) co_return callback(resp.k400_invalid_body);
			const auto id = parse_json_id(event["event_id"]);
			if (id == -1 || !changes.emplace(id, &event).second) co_return callback(resp.k400_invalid_body);
		}

		try
		{
			auto db = drogon::app().getDbClient();
			const bool postgres = db->type() == drogon::orm::ClientType::PostgreSQL;
			const auto select = event_sql(postgres);
			const auto save = override_sql(postgres);
			using drogon::orm::TransactionType;
			auto tx = co_await db->newTransactionCoro(postgres ? TransactionType::Deferred : TransactionType::Immediate);
			const auto reject = [&](api::response_t response)
			{
				tx->rollback();
				callback(std::move(response));
			};
			try
			{
				Json::StreamWriterBuilder writer;
				writer["indentation"] = "";
				for (const auto& [id, change]: changes)
				{
					const auto rows = co_await tx->execSqlCoro(select, id, user);
					if (rows.empty()) co_return reject(resp.k404_not_found);
					const auto row = rows.front();
					const auto limits = field_json(row, "restrictions");
					if (row["finished"].as< bool >() || (limits.isObject() && limits["fixed"] == true))
						co_return reject(resp.k403_forbidden);
					auto transform = field_json(row, "global_transform");
					if (!transform.isNull() && !transform.isObject()) co_return reject(resp.k403_forbidden);
					auto& planner = transform["planner"];
					const auto revision = planner.get("revision", 0).asUInt();
					if (revision != (*change)["revision"].asUInt() || row["version"].as< int >() != (*change)["version"].asInt())
						co_return reject(api::response::new_response(drogon::k409Conflict));
					const auto& slots = (*change)["slots"];
					if (slots.size() != std::max(1u, row["slots"].as< unsigned >()))
						co_return reject(resp.k400_invalid_body);
					Json::Value scheduled(Json::arrayValue);
					planner["slots"] = Json::arrayValue;
					for (const auto& slot: slots)
					{
						if (!schedule_slot(slot, row, scheduled)) co_return reject(resp.k400_invalid_body);
						Json::Value rules;
						for (const auto* field: {"minutes", "fixed", "after", "before", "start"})
							rules[field] = slot[field];
						planner["slots"].append(std::move(rules));
					}
					planner["revision"] = revision + 1;
					const auto result = co_await tx->execSqlCoro(save, id, user, Json::writeString(writer, scheduled),
							Json::writeString(writer, transform), static_cast< std::int64_t >(revision));
					if (!result.affectedRows()) co_return reject(api::response::new_response(drogon::k409Conflict));
				}
			}
			catch (...)
			{
				tx->rollback();
				throw;
			}
			co_await coro::commit(std::move(tx));
			co_return callback(api::response::new_response(drogon::k204NoContent));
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
}
