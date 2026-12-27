#include "oauth.hpp"

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <stdexcept>

#include <drogon/utils/Utilities.h>
#include <openssl/pem.h>

namespace api::notifier
{
	namespace
	{
		std::string encode(const Json::Value& data)
		{
			Json::StreamWriterBuilder writer;
			writer["indentation"] = "";
			return drogon::utils::base64EncodeUnpadded(Json::writeString(writer, data), true);
		}

		std::string sign(EVP_PKEY* key, const std::string& data)
		{
			std::unique_ptr< EVP_MD_CTX, decltype(&EVP_MD_CTX_free) > ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
			size_t size = 0;
			const auto* bytes = reinterpret_cast< const unsigned char* >(data.data());
			if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key) != 1
					|| EVP_DigestSign(ctx.get(), nullptr, &size, bytes, data.size()) != 1)
				throw std::runtime_error("Cannot initialize OAuth signature");

			std::vector< unsigned char > signature(size);
			if (EVP_DigestSign(ctx.get(), signature.data(), &size, bytes, data.size()) != 1)
				throw std::runtime_error("Cannot sign OAuth assertion");
			return drogon::utils::base64EncodeUnpadded(signature.data(), size, true);
		}
	}

	service_account::service_account(int emulator_port)
	{
#ifdef _WIN32
		char* path = nullptr;
		_dupenv_s(&path, nullptr, "GOOGLE_APPLICATION_CREDENTIALS");
		std::unique_ptr< char, decltype(&std::free) > storage(path, std::free);
#else
		const auto* path = std::getenv("GOOGLE_APPLICATION_CREDENTIALS");
#endif
		if (!path || !*path) throw std::runtime_error("FCM requires GOOGLE_APPLICATION_CREDENTIALS");

		std::ifstream input(path);
		Json::Value account;
		Json::CharReaderBuilder reader;
		if (!input) throw std::runtime_error("FCM cannot open GOOGLE_APPLICATION_CREDENTIALS file");
		if (!Json::parseFromStream(reader, input, &account, nullptr)
				|| !account.isObject() || account["type"] != "service_account")
			throw std::runtime_error("FCM requires a service_account JSON file");

		email_ = account["client_email"].asString();
		project_ = account["project_id"].asString();
		key_id_ = account["private_key_id"].asString();
		if (email_.empty() || project_.empty() || project_.find_first_not_of(
				"abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos)
			throw std::runtime_error("FCM service account has invalid project_id or client_email");

		const auto pem = account["private_key"].asString();
		std::unique_ptr< BIO, decltype(&BIO_free) > bio(BIO_new_mem_buf(pem.data(), static_cast< int >(pem.size())), BIO_free);
		auto no_password = [](char*, int, int, void*) { return 0; };
		if (bio) key_.reset(PEM_read_bio_PrivateKey(bio.get(), nullptr, no_password, nullptr));
		if (!key_ || EVP_PKEY_base_id(key_.get()) != EVP_PKEY_RSA || EVP_PKEY_bits(key_.get()) < 2048)
			throw std::runtime_error("FCM requires an RSA private_key of at least 2048 bits");

		if (emulator_port && (!email_.ends_with(".invalid") || emulator_port < 1 || emulator_port > 65535))
			throw std::runtime_error("The local emulator requires a test account");
		client_ = drogon::HttpClient::newHttpClient(emulator_port
				? "http://127.0.0.1:" + std::to_string(emulator_port) : "https://oauth2.googleapis.com");
	}

	std::string service_account::assertion() const
	{
		Json::Value header;
		header["alg"] = "RS256";
		header["typ"] = "JWT";
		if (!key_id_.empty()) header["kid"] = key_id_;

		const auto now = static_cast< Json::Int64 >(std::time(nullptr));
		Json::Value claims;
		claims["iss"] = email_;
		claims["scope"] = "https://www.googleapis.com/auth/firebase.messaging";
		claims["aud"] = "https://oauth2.googleapis.com/token";
		claims["iat"] = now;
		claims["exp"] = now + 3600;
		const std::string data = encode(header) + "." + encode(claims);
		return data + "." + sign(key_.get(), data);
	}

	drogon::Task< std::string > service_account::access_token(bool refresh)
	{
		using namespace std::chrono;
		const auto now = steady_clock::now();
		if (!refresh && now < expires_) co_return token_;

		expires_ = {};
		auto request = drogon::HttpRequest::newHttpRequest();
		request->setMethod(drogon::Post);
		request->setPath("/token");
		request->setContentTypeString("application/x-www-form-urlencoded");
		request->setBody("grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Ajwt-bearer&assertion=" + assertion());
		const auto response = co_await client_->sendRequestCoro(request, 10.0);
		if (response->statusCode() != drogon::k200OK)
			throw std::runtime_error("OAuth token endpoint returned HTTP " + std::to_string(response->statusCode()));
		const auto& data = response->getJsonObject();
		if (!data || !data->isObject()
				|| !(*data)["access_token"].isString() || (*data)["access_token"].asString().empty()
				|| !(*data)["expires_in"].isInt() || (*data)["expires_in"].asInt() <= 0)
			throw std::runtime_error("Invalid OAuth token response (access_token or expires_in)");

		token_ = (*data)["access_token"].asString();
		expires_ = now + seconds((*data)["expires_in"].asInt()) - minutes(1);
		LOG_INFO << "FCM OAuth token obtained, expires_in=" << (*data)["expires_in"].asInt() << "s";
		co_return token_;
	}
}
