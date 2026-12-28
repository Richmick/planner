#include "calendars_ctrl.hpp"

#include <algorithm>
#include <coro.hpp>
#include <stdexcept>

namespace api::calendars
{
	namespace
	{
		// '@' is not a valid character for user-defined sources.
		coro::task< std::int64_t > personal_calendar(drogon::orm::Transaction& tx, std::int64_t user)
		{
			co_await tx.execSqlCoro("INSERT INTO calendar_types (id, description) VALUES ('@tasks', 'Personal tasks')"
					" ON CONFLICT (id) DO NOTHING");
			const auto key = std::to_string(user);
			co_await tx.execSqlCoro(
					"INSERT INTO calendars (type_id, external_id, metadata, owner_id, visibility)"
					R"( VALUES ('@tasks', $1, '{"name":"Личные задачи"}', $2, 'private'))"
					" ON CONFLICT (type_id, external_id) DO NOTHING", key, user);
			const auto rows = co_await tx.execSqlCoro(
					"SELECT id FROM calendars WHERE type_id = '@tasks' AND external_id = $1"
					" AND owner_id = $2 AND visibility = 'private'", key, user);
			if (rows.empty()) throw std::runtime_error("Personal calendar unavailable");
			const auto id = rows.front()["id"].as< std::int64_t >();
			co_await tx.execSqlCoro("INSERT INTO subscriptions (user_id, calendar_id) VALUES ($1, $2)"
					" ON CONFLICT (user_id, calendar_id) DO NOTHING", user, id);
			co_return id;
		}

		coro::task< Json::Value > create_task(std::int64_t user, const std::string& key, const std::string& name)
		{
			auto tx = co_await drogon::app().getDbClient()->newTransactionCoro();
			Json::Value event;
			try
			{
				const auto calendar = co_await personal_calendar(*tx, user);
				co_await tx->execSqlCoro("INSERT INTO events (calendar_id, external_id, name) VALUES ($1, $2, $3)"
						" ON CONFLICT (calendar_id, external_id) DO NOTHING", calendar, key, name);
				const auto rows = co_await tx->execSqlCoro(
						"SELECT id, name FROM events WHERE calendar_id = $1 AND external_id = $2", calendar, key);
				if (rows.empty()) throw std::runtime_error("Personal task unavailable");
				event["event_id"] = rows.front()["id"].as< std::int64_t >();
				event["calendar_id"] = calendar;
				event["client_id"] = key;
				event["name"] = rows.front()["name"].as< std::string >();
			}
			catch (...)
			{
				tx->rollback();
				throw;
			}
			co_await coro::commit(std::move(tx));
			co_return event;
		}
	}

	drogon::Task<> calendars_ctrl::create_event(api::request_t request, api::response_callback callback)
	{
		const auto user = parse_id(request->getHeader("user-id"));
		if (user == -1) co_return callback(resp.k401_unauthorized);
		const auto& body = request->getJsonObject();
		if (!body || !body->isObject() || !(*body)["name"].isString() || !(*body)["client_id"].isString())
			co_return callback(resp.k400_invalid_body);
		if (parse_json_id((*body)["user_id"]) != user) co_return callback(resp.k403_forbidden);

		const auto key = (*body)["client_id"].asString();
		const auto name = (*body)["name"].asString();
		if (key.empty() || key.size() > 64 || key.find('\0') != std::string::npos
				|| name.find_first_not_of(" \t\r\n") == std::string::npos || name.find('\0') != std::string::npos
				|| std::ranges::count_if(name, [](unsigned char c) { return (c & 0xc0) != 0x80; }) > 160)
			co_return callback(resp.k400_invalid_body);
		try
		{
			auto event = co_await create_task(user, key, name);
			if (event["name"].asString() != name)
				co_return callback(api::response::new_response(drogon::k409Conflict));
			co_return callback(api::response::new_json(std::move(event), drogon::k201Created));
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
