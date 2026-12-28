#pragma once

#include <vector>
#include <span>
#include <limits>
#include <utility>

#include <http_utils.hpp>
#include <math.hpp>

namespace api::gateway
{
	/// Backend choosing policy
	enum class route_policy
	{
		round_robin, round_robin_multitry, ip_hash, lru
	};
	/// Thread-local connection to certain backend  choosing policy (if connection_factor > 1)
	enum class round_policy
	{
		round_robin, ip_hash
	};
	class service;

	/// Multi-thread connection anchor
	struct backend
	{
		struct healthcheck_policy
		{
			bool enabled = false;
			float_seconds timeout{5};
			float_seconds retry_after{5};


			/// Turn up qps restriction
			std::size_t up_qps_limit = 1000;
			/// Turn up duration
			float_seconds up_duration{0};

			operator bool() const noexcept;
		};
		static constexpr inline std::size_t max_limit = std::numeric_limits< std::size_t >::max();

		backend(const backend& rhs);
		backend(service& a);

		/// Service anchor
		service& anchor;
		/// Backend local id
		std::size_t id = 0;
		/// Backend protocol + hostname [+port]
		std::string host;

		/// Connections per thread
		std::size_t connection_factor{0};
		/// The number of requests that client send without waiting for responses on previous requests
		std::size_t pipelining_depth{0};

		/// Healthcheck enabled
		healthcheck_policy healthcheck;
		/// Prepared healthcheck request object
		api::request_t healthcheck_request;
		/// Timeout (until k504_gateway_timeout)
		float_seconds timeout{5};
		/// Remaining resources
		std::atomic< std::size_t > free_limit = 0;
		/// Resources max count
		std::size_t hard_limit = max_limit;

		/// Route to connection policy
		round_policy client_policy = round_policy::round_robin;
		/// Usage (if lru used) or just id (if round robin used)
		std::atomic< std::size_t > usage;

		/// Decrement limit
		bool acquire_resource();
	};

	/// Thread-local connection to single backend
	class connection
	{
	public:
		backend& anchor;

		connection(backend& anch);

		/// Route if healthy & has free limit
		bool try_route(const api::request_t& req, api::response_callback&& callback);
		/// Route if healthy & has free limit
		template< class T >
		bool try_route(const api::request_t& req, T&& callback);
		/// Determine client
		const drogon::HttpClientPtr& get(const api::request_t& req);

	private:
		std::vector< drogon::HttpClientPtr > clients_;
		std::size_t rr_idx_ = 0;
	};

	/// Static responses set
	struct responses
	{
	public:
		response_t k204_ok = api::response::new_response(api::code::k204_no_content);

		response_t k401_unauthorized = api::response::new_401_unauthorized();
		response_t k403_forbidden = api::response::new_403_forbidden();
		response_t k404_not_found = api::response::new_404_not_found();
		response_t k419_invalid_csrf = api::response::new_response(api::code::k419_auth_timeout);
		response_t k421_service_down = api::response::new_response(api::code::k421_misdirected_request);
		response_t k421_frontend_down = api::response::new_response(api::code::k421_misdirected_request);

		response_t k500_internal = api::response::new_response(api::code::k500_internal);
		response_t k502_bad_gateway = api::response::new_response(api::code::k502_bad_gateway);
		response_t k504_timeout = api::response::new_response(api::code::k504_timeout);

		responses();
		static const responses& instance();

	private:
		static responses* instance_;
	};

	/// Service proxy
	class service
	{
	public:
		struct proxy_callback
		{
			drogon::AdviceCallback callback;
			backend* back = nullptr;
			void operator()(drogon::ReqResult result, const drogon::HttpResponsePtr& resp);
		};

		/// Configuration time status
		bool exists() const;
		/// Same as exists()
		operator bool() const;

		/// Initialize with config (if present)
		void init(const Json::Value& config);
		/// Proxy request with default handler (proxy back to user or send k502_bad_gateway)
		void redirect(const api::request_t& req, api::response_callback&& callback, bool as_is = false);
		/// Proxy request with default handler (proxy back to user or send k502_bad_gateway)
		template< class T >
		void redirect(const api::request_t& req, bool as_is, T&& callback);

	private:
		route_policy backend_policy_ = route_policy::round_robin;
		std::vector< backend > backends_;
		std::atomic< std::size_t > rr_idx_ = 0;
		drogon::IOThreadStorage< std::vector< connection > > connections_;
		std::mutex lru_ctrl_mtx_;
	};
}

template< class T >
bool api::gateway::connection::try_route(const api::request_t& req, T&& callback)
{
	if (!anchor.acquire_resource()) return false;
	callback.back = &anchor;
	get(req)->sendRequest(req, std::move(callback), anchor.timeout.count());
	return true;
}
template< class T >
void api::gateway::service::redirect(const api::request_t& req, bool as_is, T&& callback)
{
	if (!exists())
	{
		callback.callback(responses::instance().k421_service_down);
		return;
	}
	route_policy backend_p = backend_policy_;
	req->setPassThrough(as_is);
	switch (backend_p)
	{
	case route_policy::round_robin:
	case route_policy::round_robin_multitry:
	{
		std::size_t index = ++rr_idx_;
		if (index == 0) LOG_WARN << "round-robin route index owerflow";
		index %= backends_.size();
		if (connections_->operator[](index).try_route(req, std::move(callback))) return;
		if (backend_p == route_policy::round_robin_multitry)
		{
			std::size_t start = index;
			while (index = index++ % backends_.size(), index != start)
			{
				if (connections_->operator[](index).try_route(req, std::move(callback)))
				{
					LOG_TRACE << "send to backend " << index;
					return;
				}
			}
		}
		break;
	}
	case route_policy::ip_hash:
	{
		using ipv6_represent = std::span< const std::uint32_t, 4 >;
		trantor::InetAddress peer = req->getPeerAddr();
		std::size_t index;
		if (peer.isIpV6()) index = api::fnv1a(std::as_bytes(ipv6_represent{peer.ip6NetEndian(), 4}));
		else index = std::hash< std::uint32_t >{}(peer.ipNetEndian());

		if (connections_->operator[](index % backends_.size()).try_route(req, std::move(callback)))
		{
			LOG_TRACE << "send to backend " << index % backends_.size();
			return;
		}
		break;
	}
	case route_policy::lru:
	{
		std::unique_lock lock{lru_ctrl_mtx_};
		std::size_t best = std::numeric_limits< std::size_t >::max();
		std::size_t best_id = 0;
		for (std::size_t i = 0; i < backends_.size(); i++)
		{
			backend& back = backends_[i];
			std::size_t limit = back.free_limit;
			if (limit == 0) continue;
			std::size_t usage = back.usage;
			if (best > usage)
			{
				best = usage;
				best_id = i;
			}
		}
		if (best != std::numeric_limits< std::size_t >::max())
		{
			backend& back = backends_[best_id];
			back.usage++;
			if (back.acquire_resource())
			{
				lock.unlock();
				callback.back = &back;
				connections_->operator[](best_id).get(req)
						->sendRequest(req, std::move(callback), back.timeout.count());
				LOG_TRACE << "send to backend " << best_id;
				return;
			}
		}
		break;
	}
	default:
		std::unreachable();
	}
	LOG_TRACE << "reject";
	callback.callback(responses::instance().k502_bad_gateway);
}

