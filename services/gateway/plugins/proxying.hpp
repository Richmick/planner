#pragma once

#include <optional>
#include <drogon/plugins/Plugin.h>
#include <drogon/drogon.h>
#include <http_utils.hpp>
#include "service.hpp"

namespace api::gateway
{
	class proxy_plugin;

	/// User profile data
	struct profile
	{
		std::int64_t id = 0;
		std::string name;
		std::string subscribes;
		bool is_admin = false;
	};

	/// Main plugin
	class proxy_plugin: public drogon::Plugin< proxy_plugin >
	{
	public:
		service frontend;
		service users;
		service calendars;
		service scheduler;
		service notifier;

		/// Initialize service data (called when drogon::app().run())
		void initAndStart(const Json::Value& cfg) override;
		/// Exit handler
		void shutdown() override;
		/// Instance for accessing
		static proxy_plugin& instance();

	private:
		struct login_callback: public service::proxy_callback
		{
			drogon::SessionPtr session;
			void operator()(drogon::ReqResult result, const api::response_t& resp);
		};
		static proxy_plugin* instance_;
		responses resp;

		/// Handler for preventing routes & proxing forward
		void pre_route(const drogon::HttpRequestPtr& req,
					drogon::AdviceCallback&& immediate_response,
					drogon::AdviceChainCallback&& chained_response);
	};
}
template<>
std::optional< api::gateway::profile > drogon::fromResponse(const drogon::HttpResponse& resp);
