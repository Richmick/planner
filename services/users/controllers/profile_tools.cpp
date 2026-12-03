#include "profiles.hpp"

#include <http_utils.hpp>

api::expected< api::users::login_data> api::users::ctrl::profiles::parse_login(const api::request_t& req)
{
	const std::shared_ptr< Json::Value >& body = req->getJsonObject();
	if (!body || !body->isObject())
	{
		return api::unexpected{resp.k400_not_json};
	}
	login_data res;
	res.remember_me = body->get("remember_me", true).as< bool >();
	res.refresh = body->get("refresh", "").asString();
	if (!res.refresh.empty())
	{
		return res;
	}
	res.nickname = body->get("nickname", "").asString();
	res.password = body->get("password", "").asString();
	if (res.nickname.empty() || res.password.empty())
	{
		return api::unexpected{resp.k400_missing_obligatory_login};
	}
	return res;
}
api::expected< api::users::register_data> api::users::ctrl::profiles::parse_register(const api::request_t& req)
{
	const std::shared_ptr< Json::Value >& body = req->getJsonObject();
	if (!body || !body->isObject())
	{
		return api::unexpected{resp.k400_not_json};
	}
	register_data res;
	res.nickname = body->get("nickname", "").asString();
	res.email = body->get("email", "").asString();
	res.password = body->get("password", "").asString();
	if (res.nickname.empty() || res.email.empty() || res.password.empty())
	{
		return api::unexpected{resp.k400_missing_obligatory_register};
	}
	if (res.password.length() < pw_min_length)
	{
		return api::unexpected{resp.k400_password_too_short};
	}
	return res;
}
drogon::Task< std::optional< std::pair< std::string, drogon::Cookie > > >
		api::users::ctrl::profiles::generate_session_token(id_t uid)
{
	if (used_key_ < 0)
	{
		co_return std::nullopt;
	}
	drogon::nosql::RedisClientPtr redisClient = drogon::app().getRedisClient();
	try
	{
		static constexpr const char header_fmt[] = R"""({{"type":"JWT","alg":"HS256","kid":"{}","crit":["exp"],"exp":{}}})""";
		static constexpr const char payload_fmt[] = R"""({{"id":{},"uid":{},"role":"{}"}})""";
		constexpr std::size_t role_maxlen = 10;

		constexpr std::size_t header_max = std::size(header_fmt)
				+ std::numeric_limits< std::uint64_t >::digits10 * 2;
		constexpr std::size_t payload_max = std::size(payload_fmt)
				+ std::numeric_limits< std::uint64_t >::digits10 * 2 + role_maxlen;
		constexpr std::size_t signature_max = crypto_auth_hmacsha256_BYTES;
		constexpr std::size_t header_enc_max = sodium_base64_ENCODED_LEN(header_max, base64_variant);
		constexpr std::size_t payload_enc_max = sodium_base64_ENCODED_LEN(payload_max, base64_variant);
		constexpr std::size_t enc_max = header_enc_max + payload_enc_max + 1;
		constexpr std::size_t signature_enc_max = sodium_base64_ENCODED_LEN(signature_max, base64_variant);

		char header[header_max];
		char payload[payload_max];
		unsigned char signature[signature_max];

		const drogon::nosql::RedisResult& reddis_res = co_await redisClient->execCommandCoro("incr RTOKEN_ID");
		std::int64_t rtoken_id = reddis_res.asInteger();
		std::uint64_t kid = used_key_;
		auto exp = std::chrono::duration_cast< std::chrono::seconds >((std::chrono::utc_clock::now()
						+ rtoken_lifetime).time_since_epoch());

		std::format_to_n_result fmt_res = std::format_to_n(header, std::size(header), header_fmt, kid, exp.count());
		*fmt_res.out = '\0';
		std::size_t header_len = fmt_res.size;
		fmt_res = std::format_to_n(payload, payload_max - 1, payload_fmt, rtoken_id, uid, "user");
		*fmt_res.out = '\0';
		std::size_t payload_len = fmt_res.size;

		// payload -> Base64
		std::optional< std::pair< std::string, drogon::Cookie > > res;
		res.emplace();
		res->first.resize_and_overwrite(enc_max, [header, header_len, payload, payload_len](char* buf, std::size_t sz)
		{
			sodium_bin2base64(buf, sz - 1, reinterpret_cast< const unsigned char* >(header), header_len, base64_variant);
			std::size_t offset = sodium_base64_encoded_len(header_len, base64_variant) - 1;
			buf[offset++] = '.';
			sodium_bin2base64(buf + offset, sz - offset, reinterpret_cast< const unsigned char* >(payload), payload_len, base64_variant);
			return offset + sodium_base64_encoded_len(payload_len, base64_variant) - 1;
		});

		// hmac sha256 + Base64 -> signature
		if (crypto_auth_hmacsha256(signature, reinterpret_cast< const unsigned char* >(res->first.data()),
					res->first.length(), valid_keys_.at(kid).data()) != 0)
		{
			LOG_ERROR << "failed to sign rtoken " << res->first << " with key #" << kid;
			co_return std::nullopt;
		}
		std::string signature_enc;
		signature_enc.resize_and_overwrite(signature_enc_max, [&signature](char* buf, std::size_t sz){
						sodium_bin2base64(buf, sz, signature, signature_max, base64_variant);
						return signature_enc_max - 1;
					});

		res->second.setKey("PLANNER-JWT-SIG");
		res->second.setValue(std::move(signature_enc));
		res->second.setHttpOnly(true);
		res->second.setSameSite(drogon::Cookie::SameSite::kStrict);
		co_return res;
	}
	catch (const std::exception& e)
	{
		LOG_ERROR << "failed to increment refresh token id sequence head (reddis): " << e.what();
	}
	co_return std::nullopt;
}
drogon::Task< api::response_t >
		api::users::ctrl::profiles::validate_session_token(const std::string& token, const api::request_t& req)
{
	struct parsing_state
	{
		std::string decoded;
		bool decode(std::string_view data)
		{
			decoded.resize(0);
			decoded.resize_and_overwrite(data.size(), [data](char* buf, std::size_t sz) -> std::size_t
			{
				std::size_t res_len = 0;
				if (sodium_base642bin(reinterpret_cast< unsigned char* >(buf), sz,
							data.data(), data.length(), nullptr, &res_len, nullptr, base64_variant))
				{
					return 0;
				}
				return res_len;
			});
			return !decoded.empty();
		}
	};
	std::string::size_type dot_offset = token.find_first_of('.');
	if (dot_offset == std::string::npos) co_return resp.k400_invalid_token;
	try
	{
		std::string_view header{token.data(), dot_offset};
		std::string_view payload = std::string_view{token}.substr(dot_offset + 1);
		std::string_view signature = req->getCookie("PLANNER-JWT-SIG");
		LOG_INFO << "Validating token: " << header << '.' << payload << '.' << signature;
		if (signature.empty())
		{
			LOG_INFO << "Token missing fields";
			co_return resp.k400_invalid_token;
		}

		// Parse header
		parsing_state state;
		state.decoded.reserve(std::max({header.size(), payload.size(), signature.size()}));
		if (!state.decode(header))
		{
			LOG_INFO << "Invalid token header encoding";
			co_return resp.k400_invalid_token;
		}
		LOG_INFO << "Validating refresh token header: " << state.decoded;

		Json::CharReaderBuilder reader;
		reader["collectComments"] = false;
		std::istringstream in{state.decoded};
		Json::Value value;
		const Json::Value& cvalue = value;
		std::string errs;
		if (!Json::parseFromStream(reader, in, &value, &errs))
		{
			LOG_INFO << "Token header parse error (rejecting): " << errs;
			co_return resp.k400_invalid_token;
		}

		// Header validation
		if ((cvalue["type"] != "JWT") || (cvalue["alg"] != "HS256"))
		{
			LOG_INFO << "Invalid token header type+alg";
			co_return resp.k400_invalid_token;
		}
		std::int64_t kid = std::stoll(cvalue["kid"].asString());
		auto key_iter = valid_keys_.find(kid);
		if (key_iter == valid_keys_.end())
		{
			LOG_INFO << "Invalid token key id: " << kid;
			co_return resp.k400_invalid_token;
		}
		auto now = std::chrono::duration_cast< std::chrono::seconds >(std::chrono::utc_clock::now().time_since_epoch());
		if (cvalue["exp"].as< std::int64_t >() < now.count())
		{
			LOG_INFO << "Expired token";
			co_return resp.k400_expired_token;
		}

		// Signature validation
		if (!state.decode(signature))
		{
			LOG_INFO << "Invalid signature encoding";
			co_return resp.k400_invalid_token;
		}
		std::uint8_t valid_hash[crypto_auth_hmacsha256_BYTES];
		if (crypto_auth_hmacsha256_verify(valid_hash,
					reinterpret_cast< const unsigned char* >(state.decoded.data()),
					state.decoded.length(), key_iter->second.data()) != 0)
		{
			LOG_INFO << "Invalid signature";
			co_return resp.k400_invalid_token;
		}

		// Parse payload
		if (!state.decode(payload))
		{
			LOG_INFO << "Invalid payload encoding";
			co_return resp.k400_invalid_token;
		}
		LOG_INFO << "Validating refresh payload: " << state.decoded;

		in = std::istringstream{std::move(state.decoded)};
		if (!Json::parseFromStream(reader, in, &value, &errs))
		{
			LOG_INFO << "Token payload parse error (rejecting): " << errs;
			co_return resp.k400_invalid_token;
		}

		// Payload validation
		std::int64_t tid = cvalue["id"].as< std::uint64_t >();
		std::int64_t uid = cvalue["uid"].as< std::uint64_t >();
		// not in black list
		// check version

		value.clear();

		LOG_INFO << "User #" << uid << " successfully authorithed with token #" << tid;
		value["id"] = uid;
		std::optional rtoken = co_await generate_session_token(uid);
		if (rtoken) value["refresh"] = rtoken->first;

		api::response_t resp = drogon::HttpResponse::newHttpJsonResponse(std::move(value));
		if (rtoken) resp->addCookie(std::move(rtoken->second));
		co_return resp;
	}
	catch (const std::exception&)
	{
		LOG_INFO << "Invalid token (exception)";
		co_return resp.k400_invalid_token;
	}
}