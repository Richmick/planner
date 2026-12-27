#pragma once

#include <chrono>
#include <memory>
#include <string>

#include <drogon/HttpClient.h>
#include <openssl/evp.h>

namespace api::notifier
{
	class service_account
	{
		std::unique_ptr< EVP_PKEY, decltype(&EVP_PKEY_free) > key_{nullptr, EVP_PKEY_free};
		std::string email_;
		std::string project_;
		std::string key_id_;
		std::string token_;
		std::chrono::steady_clock::time_point expires_{};
		drogon::HttpClientPtr client_;

		std::string assertion() const;

	public:
		explicit service_account(int emulator_port);
		const std::string& project() const { return project_; }
		drogon::Task< std::string > access_token(bool refresh);
	};
}
