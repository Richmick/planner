#include "poller.hpp"

api::request_t api::calendars::ruz::client_settings::new_api_request()
{
	api::request_t req = drogon::HttpRequest::newHttpRequest();
	req->setMethod(drogon::Get);
	req->addHeader("Accept", "application/json");
	return req;
}
coro::task< std::shared_ptr< Json::Value > >
		api::calendars::ruz::poller::fetch(api::request_t req, std::size_t attempts)
{
	auto* loop = client_.client->getLoop();
	auto lock = co_await poll_mutex_.scoped_lock(loop);
	if (client_settings::clock::now() < client_.retry_after)
	{
		throw std::runtime_error("ruz is temporarily unavailable");
	}

	for (int attempt = 0; attempt < attempts; attempt++)
	{
		const auto delay = client_.next_request - client_settings::clock::now();
		if (delay > client_settings::clock::duration::zero())
		{
			co_await coro::sleep(loop, float_seconds{delay});
		}
		if (!drogon::app().isRunning() || stopped_.test())
		{
			throw std::runtime_error("calendar service is stopping");
		}

		client_.next_request = client_settings::clock::now() + client_.interval;
		try
		{
			api::response_t resp = co_await client_.client->sendRequestCoro(req, client_.timeout.count());
			const api::code_t status = resp->statusCode();
			if (!api::code::ok(status))
			{
				if (api::code::internal(status) || (status == api::code::k408_timeout)
							|| (status == api::code::k429_too_many_requests)) continue;
				throw std::runtime_error("HTTP " + std::to_string(status));
			}
			const std::shared_ptr< Json::Value >& res = resp->jsonObject();
			if (!res) throw std::runtime_error("response JSON invalid: " + resp->getJsonError());
			co_return res;
		}
		catch (const drogon::HttpException& error)
		{
			LOG_WARN << "ruz fetch error: " << error.what();
			if (!is_temporary_failure(error.code())) throw;
		}

		client_.next_request = client_settings::clock::now() + std::max(client_.interval, client_.retry_interval);
		if (attempt == 0) continue;
	}
	client_.retry_after = client_.next_request;
	throw std::runtime_error("request failed after all retries");
}
