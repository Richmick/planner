#include "fcm.hpp"

#include <charconv>
#include <http_utils.hpp>

namespace api::notifier
{
	namespace
	{
		bool unregistered(const drogon::HttpResponsePtr& response)
		{
			const auto& json = response->getJsonObject();
			if (!json || !json->isObject() || !(*json)["error"].isObject()) return false;
			const auto& details = (*json)["error"]["details"];
			if (!details.isArray()) return false;
			for (const auto& detail: details)
			{
				if (detail.isObject() && detail["@type"] == "type.googleapis.com/google.firebase.fcm.v1.FcmError"
						&& detail["errorCode"] == "UNREGISTERED") return true;
			}
			return false;
		}

		int retry_after(const drogon::HttpResponsePtr& response)
		{
			const auto& value = response->getHeader("retry-after");
			int seconds = 0;
			const auto end = value.data() + value.size();
			const auto parsed = std::from_chars(value.data(), end, seconds);
			if (parsed.ec != std::errc{} || parsed.ptr != end || seconds < 0) seconds = 0;
			return response->statusCode() == 429 ? std::max(60, seconds) : seconds;
		}
	}

	fcm::fcm(int emulator_port): account_(emulator_port)
	{
		client_ = drogon::HttpClient::newHttpClient(emulator_port
				? "http://127.0.0.1:" + std::to_string(emulator_port) : "https://fcm.googleapis.com");
	}

	drogon::Task< result > fcm::send(const Json::Value& message)
	{
		Json::Value body;
		body["message"] = message;
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			std::string token;
			try
			{
				token = co_await account_.access_token(attempt != 0);
			}
			catch (const drogon::HttpException& error)
			{
				LOG_WARN << "FCM OAuth connection failed: " << error.what();
				co_return result{delivery::retry};
			}
			catch (const std::runtime_error& error)
			{
				LOG_WARN << "FCM OAuth failed: " << error.what();
				co_return result{delivery::retry};
			}
			auto request = drogon::HttpRequest::newHttpJsonRequest(body);
			request->setMethod(drogon::Post);
			request->setPath("/v1/projects/" + project() + "/messages:send");
			request->setPathEncode(false);
			request->addHeader("Authorization", "Bearer " + token);

			const auto response = co_await client_->sendRequestCoro(request, 10.0);
			const int code = response->statusCode();
			if (code == 200) co_return result{delivery::sent};
			if (code == 401 && attempt == 0)
			{
				LOG_WARN << "FCM returned HTTP 401, refreshing OAuth token and retrying once";
				continue;
			}
			if (code == 404 && unregistered(response)) co_return result{delivery::unregistered};

			if (code == 400) co_return result{delivery::rejected};
			LOG_WARN << "FCM returned HTTP " << code;
			co_return result{delivery::retry, retry_after(response)};
		}
		co_return result{delivery::retry};
	}
}
