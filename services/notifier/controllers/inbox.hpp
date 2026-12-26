#pragma once

#include <http_utils.hpp>

namespace api::notifier
{
	void init_database();

	class inbox: public drogon::HttpController< inbox >
	{
	public:
		static void initPathRouting();
		drogon::Task<> receive(request_t request, response_callback callback);
		drogon::Task<> list(request_t request, response_callback callback);
		drogon::Task<> device(request_t request, response_callback callback);
		void config(const request_t& request, response_callback&& callback);

	private:
		static std::int64_t header_id(std::string_view value);
	};
}
