#pragma once

#include <drogon/HttpController.h>
#include <http_utils.hpp>

namespace api::frontend::ctrl
{
	class admin: public drogon::HttpController< admin >
	{
	public:
		admin();

		static void initPathRouting();

		void load_test(const api::request_t& req, api::response_callback&& callback);

	private:
		std::string sessid_key;
	};
}
