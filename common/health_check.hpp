#pragma once

#include <drogon/plugins/Plugin.h>
#include <drogon/HttpSimpleController.h>
#include <http_utils.hpp>

namespace api::plugins
{
	class health_check;
	class healthcheck_endpoint: public drogon::HttpSimpleController< healthcheck_endpoint, false >
	{
	public:
		friend class api::plugins::health_check;

		/// Fictive method (body inside initAndStart instead)
		static void initPathRouting();
		/// Api endpoint
		void asyncHandleHttpRequest(const api::request_t& req, api::response_callback&& callback) override;
	};
	class health_check: public drogon::Plugin< health_check >
	{
	public:
		/// Initialize service data (called when drogon::app().run())
		void initAndStart(const Json::Value& cfg) override;
		/// Exit handler
		void shutdown() override;

	private:
		healthcheck_endpoint endpoint_;
	};
}
