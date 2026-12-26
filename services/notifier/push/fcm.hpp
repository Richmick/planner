#pragma once

#include "oauth.hpp"

namespace api::notifier
{
	enum class delivery { sent, unregistered, rejected, retry };

	struct result
	{
		delivery status;
		int retry_after = 0;
	};

	class fcm
	{
		service_account account_;
		drogon::HttpClientPtr client_;

	public:
		explicit fcm(int emulator_port);
		const std::string& project() const { return account_.project(); }
		drogon::Task< result > send(const Json::Value& message);
	};
}
