#include "profiles.hpp"

api::expected< api::users::login_data> api::users::ctrl::profiles::parse_login(const api::request_t& req)
{
	const std::shared_ptr< Json::Value >& body = req->getJsonObject();
	if (!body || !body->isObject())
	{
		return api::unexpected{resp.k400_not_json};
	}
	login_data res;
	res.refresh = body->get("refresh", "").asString();
	if (!res.refresh.empty())
	{
		return res;
	}
	res.remember_me = body->get("remember_me", true).as< bool >();
	res.nickname = body->get("nickname", "").asString();
	res.password = body->get("password", "").asString();
	if (res.nickname.empty() || res.password.empty())
	{
		return api::unexpected{resp.k400_missing_obligatory_login};
	}
	return res;
}
api::expected< api::users::register_data > api::users::ctrl::profiles::parse_register(const api::request_t& req)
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
		api::users::ctrl::profiles::generate_session_token(id_t uid, id_t sid, id_t previous_id)
{
	if (used_key_ < 0)
	{
		co_return std::nullopt;
	}
	drogon::nosql::RedisClientPtr redisClient = drogon::app().getRedisClient();
	std::int64_t rtoken_id;
	std::int64_t kid = used_key_;
	std::chrono::seconds exp;
	try
	{
		if (sid != 0)
		{
			std::string sid_key = "S:" + std::to_string(sid);
			co_await redisClient->execCommandCoro("watch %s", sid_key.c_str());
			drogon::nosql::RedisResult redis_res = co_await redisClient->execCommandCoro("get %s", sid_key.c_str());
			if (redis_res.isNil())
			{
				throw std::runtime_error{"unknown session id"};
			}
			std::string actual_id_str = redis_res.asString();
			std::int64_t actual_id = 0;
			auto [end_ptr, err] = std::from_chars(actual_id_str.c_str(), actual_id_str.c_str() + actual_id_str.length(), actual_id);
			if (err != std::errc{})
			{
				LOG_ERROR << "failed to parse actual token id for session " << sid_key << " value was " << actual_id_str;
				co_return std::nullopt;
			}
			if (actual_id != previous_id)
			{
				LOG_WARN << "multiple session #" << sid << " access: tids = ["
						<< previous_id << " -> " << rtoken_id << "] uid = " << uid;
				try
				{
					co_await redisClient->execCommandCoro("del %s", sid_key.c_str());
					co_await redisClient->execCommandCoro("unwatch %s", sid_key.c_str());
				}
				catch (...)
				{}
				throw std::runtime_error{"token version differs"};
			}

			rtoken_id = (co_await redisClient->execCommandCoro("incr RTOKEN_ID")).asInteger();
			auto transaction = co_await redisClient->newTransactionCoro();
			exp = std::chrono::duration_cast< std::chrono::seconds >((std::chrono::utc_clock::now()
							+ rtoken_lifetime).time_since_epoch());
			co_await transaction->execCommandCoro("set %s %d EXAT %d", sid_key.c_str(), rtoken_id, exp.count());
			co_await transaction->executeCoro();
		}
		else
		{
			sid = (co_await redisClient->execCommandCoro("incr SESSION_ID")).asInteger();
			rtoken_id = (co_await redisClient->execCommandCoro("incr RTOKEN_ID")).asInteger();
			exp = std::chrono::duration_cast< std::chrono::seconds >((std::chrono::utc_clock::now()
							+ rtoken_lifetime).time_since_epoch());
			std::string sid_key = "S:" + std::to_string(sid);
			co_await redisClient->execCommandCoro("set %s %d EXAT %d", sid_key.c_str(), rtoken_id, exp.count());
		}
	}
	catch (const drogon::nosql::RedisException& e)
	{
		LOG_ERROR << "redis exception: " << e.what();
		co_return std::nullopt;
	}

	std::string header = std::format(R"""({{"type":"JWT","alg":"HS256","kid":"{}","crit":["exp"],"exp":{}}})""", kid, exp.count());
	std::string payload = std::format(R"""({{"jti":{},"sid":{},"uid":{},"role":"{}"}})""", rtoken_id, sid, uid, "user");

	// payload -> Base64
	std::optional< std::pair< std::string, drogon::Cookie > > res;
	res.emplace();
	std::size_t enc_header_len = sodium_base64_encoded_len(header.length(), base64_variant) - 1;
	std::size_t enc_payload_len = sodium_base64_encoded_len(payload.length(), base64_variant) - 1;
	res->first.resize_and_overwrite(enc_header_len + 2 + enc_payload_len,
				[&header, &payload, enc_header_len, enc_payload_len](char* buf, std::size_t sz)
	{
		sodium_bin2base64(buf, sz - 1, reinterpret_cast< const unsigned char* >(header.c_str()), header.length(), base64_variant);
		std::size_t offset = enc_header_len;
		buf[offset++] = '.';
		sodium_bin2base64(buf + offset, sz - offset, reinterpret_cast< const unsigned char* >(payload.c_str()), payload.length(), base64_variant);
		return offset + enc_payload_len;
	});

	// hmac sha256 + Base64 -> signature
	constexpr std::size_t signature_max = crypto_auth_hmacsha256_BYTES;
	constexpr std::size_t signature_enc_max = sodium_base64_ENCODED_LEN(signature_max, base64_variant);
	unsigned char signature[signature_max];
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

	res->second.setKey(rtoken_cookie);
	res->second.setValue(std::move(signature_enc));
	res->second.setHttpOnly(true);
	res->second.setSameSite(drogon::Cookie::SameSite::kStrict);
	LOG_INFO << "generated refresh token #" << rtoken_id << " for session #" << sid << " of user #" << uid;
	co_return res;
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
		std::string_view signature = req->getCookie(rtoken_cookie);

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
			co_return resp.k401_expired_token;
		}

		// Signature validation
		if (!state.decode(signature) || state.decoded.size() != crypto_auth_hmacsha256_BYTES)
		{
			LOG_INFO << "Invalid signature encoding";
			co_return resp.k400_invalid_token;
		}
		if (crypto_auth_hmacsha256_verify(reinterpret_cast< const unsigned char* >(state.decoded.data()),
					reinterpret_cast< const unsigned char* >(token.data()), token.size(), key_iter->second.data()) != 0)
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
		std::int64_t tid = cvalue["jti"].as< std::uint64_t >();
		std::int64_t sid = cvalue["sid"].as< std::uint64_t >();
		std::int64_t uid = cvalue["uid"].as< std::uint64_t >();

		value.clear();

		LOG_INFO << "User #" << uid << " successfully authorithed with token #" << tid;
		value["id"] = uid;
		try
		{
			std::optional rtoken = co_await generate_session_token(uid, sid, tid);
			if (rtoken) value["refresh"] = rtoken->first;
			api::response_t resp = drogon::HttpResponse::newHttpJsonResponse(std::move(value));
			if (rtoken) resp->addCookie(std::move(rtoken->second));
			co_return resp;
		}
		catch (const std::exception&)
		{
			co_return resp.k401_canceled_token;
		}
	}
	catch (const std::exception&)
	{
		LOG_INFO << "Invalid token (exception)";
		co_return resp.k400_invalid_token;
	}
}