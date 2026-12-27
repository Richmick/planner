#include "calendars_ctrl.hpp"

#include <plugins/ruz/poller.hpp>

namespace api::calendars
{
	drogon::Task<> calendars_ctrl::get_sources(api::request_t, api::response_callback callback)
	{
		try
		{
			const auto rows = co_await drogon::app().getDbClient()->execSqlCoro(
					"SELECT id, description FROM calendar_types WHERE id <> '@tasks' ORDER BY id");
			Json::Value sources(Json::arrayValue);
			for (const auto& row: rows)
			{
				Json::Value source;
				source["type_id"] = row["id"].as< std::string >();
				source["description"] = row["description"].as< std::string >();
				sources.append(std::move(source));
			}
			co_return callback(api::response::new_json(std::move(sources)));
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
	}

	drogon::Task<> calendars_ctrl::create_source(api::request_t request, api::response_callback callback)
	{
		const auto& body = request->getJsonObject();
		if (!body || !body->isObject()) co_return callback(resp.k400_invalid_body);

		const Json::Value type = body->get("type_id", "");
		const Json::Value description = body->get("description", "");
		if (!type.isString() || !valid_source_type(type.asString()))
			co_return callback(resp.k400_invalid_source_type);
		if (!description.isString() || description.asString().find('\0') != std::string::npos)
			co_return callback(resp.k400_invalid_description);

		try
		{
			const auto rows = co_await drogon::app().getDbClient()->execSqlCoro(
					"INSERT INTO calendar_types (id, description) VALUES ($1, $2)"
					" ON CONFLICT (id) DO UPDATE SET description = excluded.description"
					" RETURNING id, description", type.asString(), description.asString());
			Json::Value source;
			source["type_id"] = rows.front()["id"].as< std::string >();
			source["description"] = rows.front()["description"].as< std::string >();
			co_return callback(api::response::new_json(std::move(source), drogon::k201Created));
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			co_return callback(database_error(error));
		}
	}

	drogon::Task< std::int64_t > calendars_ctrl::find_ruz_group(const std::string& name)
	{
		std::optional result = co_await ruz::poller::instance().resolve_group(name);
		if (!result) co_return -1;
		co_return *result;
	}
}
