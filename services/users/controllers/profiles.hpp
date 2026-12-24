#pragma once

#include <string>
#include <drogon/HttpController.h>
#include <sodium.h>
#include <http_utils.hpp>
#include <constants.hpp>

#include <models/users.hpp>

namespace api::users
{
	struct login_data
	{
		std::string nickname;
		std::string password;
		std::string refresh;
		bool remember_me = true;
	};
	struct register_data
	{
		std::string nickname;
		std::string email;
		std::string password;
	};

	namespace ctrl
	{
		class profiles: public drogon::HttpController< profiles >
		{
		public:
			profiles();
			void init(throwing_tag_t);

			static void initPathRouting();

			drogon::Task<> get_one(api::request_t req, api::response_callback callback, id_t id);
			drogon::Task<> update_one(api::request_t req, api::response_callback callback, id_t id);
			drogon::Task<> delete_one(api::request_t req, api::response_callback callback, id_t id);

			drogon::Task<> subscribe(api::request_t req, api::response_callback callback, id_t id);
			drogon::Task<> create_one(api::request_t req, api::response_callback callback);
			drogon::Task<> login(api::request_t req, api::response_callback callback);

		private:
			static constexpr int base64_variant = sodium_base64_VARIANT_URLSAFE;
			static constexpr int keystore_base64_variant = sodium_base64_VARIANT_ORIGINAL;
			static constexpr int keystore_keylen = crypto_auth_hmacsha256_KEYBYTES;

			struct responses
			{
			public:
				response_t k204_ok = api::response::new_response(api::code::k204_no_content);

				response_t k400_not_json = api::response::new_response(api::code::k400_bad_request);
				response_t k400_missing_obligatory_login = api::response::new_response(api::code::k400_bad_request);
				response_t k400_missing_obligatory_register = api::response::new_response(api::code::k400_bad_request);
				response_t k400_failed_auth = api::response::new_response(api::code::k400_bad_request);
				response_t k400_nickname_busy = api::response::new_response(api::code::k400_bad_request);
				response_t k400_email_busy = api::response::new_response(api::code::k400_bad_request);
				response_t k400_password_too_short = api::response::new_response(api::code::k400_bad_request);
				response_t k400_unsupported_password = api::response::new_response(api::code::k400_bad_request);
				response_t k400_invalid_token = api::response::new_response(api::code::k400_bad_request);
				response_t k401_expired_token = api::response::new_response(api::code::k401_unauthorized);
				response_t k401_canceled_token = api::response::new_response(api::code::k401_unauthorized);

				response_t k500_db_error = api::response::new_response(api::code::k500_internal);
				
				responses();
			};
			responses resp;
			std::chrono::seconds rtoken_lifetime;
			std::string rtoken_cookie;
			std::filesystem::path sig_files_prefix;
			std::unordered_map< std::int64_t, std::array< std::uint8_t, keystore_keylen > > valid_keys_;
			std::int64_t used_key_ = -1;

			api::expected< login_data > parse_login(const api::request_t& req);
			api::expected< register_data > parse_register(const api::request_t& req);
			drogon::Task< std::optional< std::pair< std::string, drogon::Cookie > > >
					generate_session_token(id_t uid, id_t sid = 0, id_t previous_id = 0);
			drogon::Task< api::response_t >
					validate_session_token(const std::string& token, const api::request_t& req);
		};
	}
}
