#include "poller.hpp"

#include <set>
#include <sstream>

namespace api::calendars::ruz
{
	coro::task<> upsert(drogon::orm::Transaction& transaction, calendar target,
				const schedule_entry& entry, bool postgresql);
	std::string legacy_external_id(const Json::Value& source);
	std::string read_legacy_key(const std::string& text);
	coro::task<> reconcile_ids(drogon::orm::Transaction& transaction, calendar target,
				std::chrono::local_days monday, const std::set< std::string >& incoming, bool postgresql);
}

coro::task<> api::calendars::ruz::upsert(drogon::orm::Transaction& transaction, calendar target,
			const schedule_entry& entry, bool postgresql)
{
	Json::Value interval;
	interval["start"] = format_utc(entry.start);
	interval["end"] = format_utc(entry.end);
	Json::Value schedule(Json::arrayValue);
	schedule.append(interval);
	Json::StreamWriterBuilder writer;
	writer["indentation"] = "";
	co_await transaction.execSqlCoro(std::format(
					"INSERT INTO events (calendar_id, external_id, name, global_scheduled, source_data, finish_before) "
					"VALUES ($1, $2, $3, $4{0}, $5{0}, $6) "
					"ON CONFLICT (calendar_id, external_id) DO UPDATE SET "
					"name = EXCLUDED.name, global_scheduled = EXCLUDED.global_scheduled, "
					"source_data = EXCLUDED.source_data, finish_before = EXCLUDED.finish_before, "
					"updated_at = CURRENT_TIMESTAMP, version = events.version + 1 "
					"WHERE events.name <> EXCLUDED.name OR events.global_scheduled <> EXCLUDED.global_scheduled "
					"OR events.source_data <> EXCLUDED.source_data OR events.finish_before IS NULL "
					"OR events.finish_before <> EXCLUDED.finish_before", (postgresql ? "::jsonb" : "")),
				target.id, entry.external_id, entry.name, Json::writeString(writer, schedule),
				Json::writeString(writer, entry.source), interval["end"].asString());
}

std::string api::calendars::ruz::legacy_external_id(const Json::Value& source)
{
	if (!source.isObject() || !source["lesson"].isObject() || !source["date"].isString())
		return {};
	return identity(source["date"].asString(), source["lesson"]);
}
std::string api::calendars::ruz::read_legacy_key(const std::string& text)
{
	Json::CharReaderBuilder reader;
	std::istringstream input(text);
	Json::Value source;
	if (!Json::parseFromStream(reader, input, &source, nullptr))
		return {};
	return legacy_external_id(source);
}

coro::task<> api::calendars::ruz::reconcile_ids(drogon::orm::Transaction& transaction, calendar target,
			std::chrono::local_days monday, const std::set< std::string >& incoming, bool postgresql)
{
	const auto rows = co_await transaction.execSqlCoro(
				"SELECT id, external_id, source_data FROM events WHERE calendar_id = $1 AND external_id IS NOT NULL "
				"AND (source_data->>'date') >= $2 AND (source_data->>'date') < $3 ORDER BY id",
				target.id, format_date(monday), format_date(monday + std::chrono::days{7}));
	std::set< std::string > existing;
	for (const auto& row: rows)
		existing.insert(row["external_id"].as< std::string >());

	for (const auto& row: rows)
	{
		const auto id = row["id"].as< std::int64_t >();
		const auto external_id = row["external_id"].as< std::string >();
		if (incoming.contains(external_id)) continue;
		if (external_id.size() <= 16)
		{
			const auto key = read_legacy_key(row["source_data"].as< std::string >());
			if (incoming.contains(key) && existing.insert(key).second)
			{
				co_await transaction.execSqlCoro("UPDATE events SET external_id = $1 WHERE id = $2", key, id);
				continue;
			}
		}
		co_await transaction.execSqlCoro("DELETE FROM events WHERE id = $1", id);
	}
}
coro::task< bool > api::calendars::ruz::poller::persist(calendar target,
			date_range range, const std::vector< schedule_entry >& entries)
{
	for (int attempt = 0; (attempt < 2) && !stopped_.test(); ++attempt)
	{
		try
		{
			std::set< std::string > incoming;
			for (const schedule_entry& entry: entries)
				incoming.insert(entry.external_id);

			const drogon::orm::DbClientPtr database = drogon::app().getDbClient();
			const bool postgresql = database->type() == drogon::orm::ClientType::PostgreSQL;
			std::shared_ptr< drogon::orm::Transaction > transaction = co_await database->newTransactionCoro();
			try
			{
				co_await reconcile_ids(*transaction, target, range.from, incoming, postgresql);
				for (const schedule_entry& entry: entries)
				{
					co_await upsert(*transaction, target, entry, postgresql);
				}
			}
			catch (...)
			{
				transaction->rollback();
				throw;
			}
			co_await coro::commit(std::move(transaction));
			co_return true;
		}
		catch (const drogon::orm::DrogonDbException& error)
		{
			LOG_ERROR << "Failed to save RUZ calendar " << target.id << ": " << error.base().what();
		}
		catch (const std::exception& error)
		{
			LOG_ERROR << "Failed to save RUZ calendar " << target.id << ": " << error.what();
		}
		if ((attempt == 0) && !stopped_.test())
		{
			co_await coro::sleep(loop_, retry_interval_);
		}
	}
	co_return false;
}
