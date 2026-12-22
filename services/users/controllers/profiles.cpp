#include "profiles.hpp"

#include <fstream>
#include <http_utils.hpp>

using api::operator""_s;

void api::users::ctrl::profiles::initPathRouting()
{
	ADD_METHOD_TO(profiles::get_one,"/api/users/{1}", drogon::Get, drogon::Options);
	//ADD_METHOD_TO(profiles::update_one,"/api/users/{1}", drogon::Put, drogon::Options);
	//ADD_METHOD_TO(profiles::delete_one,"/api/users/{1}", drogon::Delete, drogon::Options);
	//ADD_METHOD_TO(profiles::subscribe, "/api/users/{1}/subscribe", drogon::Post, drogon::Options);

	ADD_METHOD_TO(profiles::login, "/api/login", drogon::Post, drogon::Options);
	ADD_METHOD_TO(profiles::create_one,"/api/auth/logup", drogon::Post, drogon::Options);
}

api::users::ctrl::profiles::profiles()
{
	init(api::throwing_tag);
}
void api::users::ctrl::profiles::init(throwing_tag_t)
{
	const Json::Value& cfg = drogon::app().getCustomConfig();
	rtoken_cookie = cfg.get("rtoken_cookie", "PLANNER-JWT-SIG").asString();
	sig_files_prefix = cfg.get("sign_key_file_prefix", "./jwt_sig").asString();
	rtoken_lifetime = std::chrono::seconds{cfg.get("rtoken_lifetime", 604800).as< std::int64_t >()};
	if (rtoken_lifetime.count() <= 0) throw std::invalid_argument{"rtoken lifetime cannot be nonpositive"};
	bool generate_key_if_not_exists = cfg.get("generate_key_if_not_exists", false).as< bool >();

	const Json::Value& valid = cfg["sign_keys"];
	if (!valid.isNull() && !valid.isArray()) throw std::invalid_argument{"valid keys must be an array of integers"};
	valid_keys_.reserve(valid.size());
	for (const Json::Value& i: valid)
	{
		std::int64_t kid = i.as< std::int64_t >();
		if (kid < 0) throw std::invalid_argument{"key id cannot be negative"};
		used_key_ = std::max(used_key_, kid);

		std::pair key = valid_keys_.try_emplace(kid);
		if (!key.second) throw std::invalid_argument{"repeated key id"};

		std::filesystem::path file_path = sig_files_prefix;
		file_path.concat("_" + std::to_string(kid) + ".key");
		std::ifstream file{file_path};
		if (!file)
		{
			if (!generate_key_if_not_exists)
			{
				throw std::runtime_error{"failed to open key file for read"};
			}
			std::ofstream ofile{file_path};
			if (!ofile)
			{
				throw std::runtime_error{"failed to open key file for read or write"};
			}
			LOG_INFO << "Generating key #" << kid;
			crypto_auth_hmacsha256_keygen(key.first->second.data());

			constexpr std::size_t signature_enc_max = sodium_base64_ENCODED_LEN(keystore_keylen, keystore_base64_variant);
			std::string enc;
			enc.resize_and_overwrite(signature_enc_max, [&key](char* buf, std::size_t sz)
			{
				sodium_bin2base64(buf, sz, key.first->second.data(), keystore_keylen, keystore_base64_variant);
				return signature_enc_max - 1;
			});

			if (!(ofile << enc)) throw std::runtime_error{"failed to write key"};
			continue;
		}

		LOG_INFO << "Loading key #" << kid;
		std::string sig_enc;
		if (!std::getline(file, sig_enc)) throw std::runtime_error{"failed to read key"};

		if (sodium_base642bin(key.first->second.data(), keystore_keylen,
					sig_enc.data(), sig_enc.length(), " \n\t", nullptr, nullptr, keystore_base64_variant))
		{
			throw std::runtime_error{"failed to decode key"};
		}
	}

	if (rtoken_cookie.empty()) used_key_ = -1;
	drogon::nosql::RedisClientPtr redisClient = drogon::app().getRedisClient();
	if (!redisClient) used_key_ = -1;
	LOG_INFO << "Profiles custom config parsing finished: rtoken support " << (used_key_ == -1 ? "disabled" : "enabled");
}

drogon::Task<> api::users::ctrl::profiles::get_one(api::request_t req,
			api::response_callback callback, id_t id)
{
	drogon::orm::DbClientPtr sql_client = drogon::app().getDbClient();
	drogon::orm::Result req_res;
	try
	{
		req_res = co_await sql_client->execSqlCoro("SELECT nickname, email FROM profiles WHERE id = $1;", id);
	}
	catch (const drogon::orm::DrogonDbException& e)
	{
		LOG_ERROR << "Database error: " << e.base().what();
		callback(api::response::new_error(drogon::HttpStatusCode::k500InternalServerError,
					"DB_ERROR"_s, "Internal database error"_s));
		co_return;
	}
	if (req_res.size() < 1)
	{
		callback(api::response::new_error(drogon::HttpStatusCode::k404NotFound,
					"NOT_FOUND"_s, "Not found or forbidden"_s));
		co_return;
	}
	if (req_res.size() > 1)
	{
		LOG_ERROR << "User with id " << id << " found multiple times";
	}
	Json::Value res;
	res["nickname"] = req_res.front()[0].c_str();
	res["email"] = req_res.front()[1].c_str();
	auto response = drogon::HttpResponse::newHttpJsonResponse(std::move(res));
	callback(response);
}
drogon::Task<> api::users::ctrl::profiles::login(api::request_t req, api::response_callback callback)
{
	api::expected< login_data > body = parse_login(req);
	if (!body || (body->nickname.empty() && body->refresh.empty()))
	{
		co_return callback(body.error());
	}
	if (!body->refresh.empty())
	{
		co_return callback(co_await validate_session_token(body->refresh, req));
	}

	drogon::orm::DbClientPtr sql_client = drogon::app().getDbClient();
	drogon::orm::Result req_res;
	try
	{
		LOG_INFO << "User \"" << body->nickname << "\" trying to log in";
		req_res = co_await sql_client->execSqlCoro("SELECT id, password FROM profiles WHERE nickname = $1;", body->nickname);
	}
	catch (const drogon::orm::DrogonDbException& e)
	{
		LOG_ERROR << "Database error: " << e.base().what();
		co_return callback(api::response::new_error(drogon::HttpStatusCode::k500InternalServerError,
					"DB_ERROR"_s, "Internal database error"_s));
	}
	if (req_res.size() >= 1)
	{
		if (req_res.size() > 1)
		{
			LOG_ERROR << "User with nickname " << body->nickname << " found multiple times";
		}
		if (crypto_pwhash_str_verify(req_res.front()[1].c_str(), body->password.c_str(), body->password.length()) == 0)
		{
			Json::Value res;
			std::int64_t uid = req_res.front()[0].as< std::int64_t >();
			res["id"] = uid;
			res["nickname"] = body->nickname;
			LOG_INFO << "User \"" << body->nickname << "\" successfully logged in";
			std::optional rtoken = (body->remember_me ? co_await generate_session_token(uid) : std::nullopt);
			if (rtoken) res["refresh"] = std::move(rtoken->first);

			api::response_t resp = drogon::HttpResponse::newHttpJsonResponse(std::move(res));
			if (rtoken) resp->addCookie(std::move(rtoken->second));
			co_return callback(resp);
		}
	}
	LOG_INFO << "User \"" << body->nickname << "\" failed to log in";
	callback(api::response::new_400("FAILED"_s, "wrong login or password"_s));
}
drogon::Task<> api::users::ctrl::profiles::create_one(api::request_t req, api::response_callback callback)
{
	api::expected< register_data > body = parse_register(req);
	if (!body) co_return callback(body.error());
	std::optional< std::string > pw_hash = hash_password(body->password);
	if (!pw_hash) co_return callback(resp.k400_unsupported_password);

	drogon::orm::DbClientPtr sql_client = drogon::app().getDbClient();
	drogon::orm::Result req_res;
	try
	{
		LOG_INFO << "Trying to register user \"" << body->nickname << "\" with email " << body->email;
		req_res = co_await sql_client->execSqlCoro("INSERT INTO profiles(nickname,email,password)"
					"VALUES($1,$2,$3);", body->nickname, body->email, *pw_hash);
	}
	catch (const drogon::orm::UniqueViolation& e)
	{
		std::string_view err = e.what();
		if (err.contains("email"))
		{
			LOG_INFO << "Email is busy" << body->email;
			co_return callback(resp.k400_email_busy);
		}
		LOG_INFO << "Nickname is busy \"" << body->nickname;
		co_return callback(resp.k400_nickname_busy);
	}
	catch (const drogon::orm::DrogonDbException& e)
	{
		LOG_ERROR << "Database error: " << e.base().what();
		co_return callback(resp.k500_db_error);
	}
	LOG_INFO << "Registered \"" << body->nickname << "\" with email " << body->email;
	co_return callback(resp.k204_ok);
}
