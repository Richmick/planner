#include "proxying.hpp"

#include <span>
#include <cassert>
#include <math.hpp>

void api::gateway::service::proxy_callback::operator()(drogon::ReqResult result,
			const drogon::HttpResponsePtr& resp)
{
	assert(back != nullptr);
	if (back->healthcheck) back->free_limit++;
	if (result == drogon::ReqResult::Ok)
	{
		resp->setPassThrough(true);
		callback(resp);
	}
	else
	{
		if (trantor::Logger::logLevel() <= trantor::Logger::kTrace)
		{
			LOG_DEBUG << "<-trace-> gate-cancel";
		}
		callback(result == drogon::ReqResult::Timeout
					? responses::instance().k504_timeout
					: responses::instance().k502_bad_gateway);
	}
}

api::gateway::backend::healthcheck_policy::operator bool() const noexcept
{
	return enabled;
}
api::gateway::backend::backend(service& a):
	anchor(a)
{}
api::gateway::backend::backend(const backend& rhs):
	anchor(rhs.anchor),
	host(rhs.host),
	connection_factor(rhs.connection_factor),
	pipelining_depth(rhs.pipelining_depth),
	healthcheck(rhs.healthcheck),
	healthcheck_request(rhs.healthcheck_request),
	timeout(rhs.timeout),
	free_limit(rhs.free_limit.load(std::memory_order::relaxed)),
	hard_limit(rhs.hard_limit),
	client_policy(rhs.client_policy),
	usage(rhs.usage.load(std::memory_order::relaxed))
{}
bool api::gateway::backend::acquire_resource()
{
	if (healthcheck)
	{
		std::size_t limit = free_limit;
		if (limit == 0) return false;
		while ((limit > 0)
					&& !free_limit.compare_exchange_weak(limit, limit - 1))
		{}
		if (limit == 0) return false;
	}
	return true;
}

api::gateway::connection::connection(backend& anch):
	anchor(anch)
{}
bool api::gateway::connection::try_route(const api::request_t& req, api::response_callback&& callback)
{
	if (!anchor.acquire_resource()) return false;
	get(req)->sendRequest(req, service::proxy_callback{std::move(callback), &anchor}, anchor.timeout.count());
	return true;
}
const drogon::HttpClientPtr& api::gateway::connection::get(const api::request_t& request)
{
	std::size_t index;
	if (anchor.client_policy == round_policy::round_robin)
	{
		index = ++rr_idx_;
	}
	else
	{
		using ipv6_represent = std::span< const std::uint32_t, 4 >;
		trantor::InetAddress peer = request->getPeerAddr();
		if (peer.isIpV6()) index = api::fnv1a(std::as_bytes(ipv6_represent{peer.ip6NetEndian(), 4}));
		else index = std::hash< std::uint32_t >{}(peer.ipNetEndian());
	}

	if (clients_.size() < anchor.connection_factor)
	{
		clients_.resize(anchor.connection_factor);
	}
	drogon::HttpClientPtr& client_p = clients_[index % clients_.size()];
	if (!client_p)
	{
		client_p = drogon::HttpClient::newHttpClient(anchor.host, trantor::EventLoop::getEventLoopOfCurrentThread());
		client_p->setPipeliningDepth(anchor.pipelining_depth);
	}
	return client_p;
}

bool api::gateway::service::exists() const
{
	return !backends_.empty();
}
api::gateway::service::operator bool() const
{
	return exists();
}
void api::gateway::service::init(const Json::Value& config)
{
	if (config.isNull()) return;
	if (!config.isObject())
		throw std::runtime_error("service configuration must be an object");

	backend settings{*this};
	settings.pipelining_depth = config.get("pipelining", backend::max_limit).as< std::size_t >();
	settings.connection_factor = config.get("connection_factor", 1).as< std::size_t >();
	settings.timeout = float_seconds{config.get("timeout", 5).as< double >()};
	settings.hard_limit = config.get("free_limit", backend::max_limit).as< std::size_t >();
	settings.free_limit = settings.hard_limit;
	if (settings.connection_factor == 0 || settings.connection_factor > 100)
		throw std::runtime_error("invalid number of connections per thread");

	Json::String route = config.get("route", "rr").asString();
	if ((route == "rr") || (route == "round-robin")) backend_policy_ = route_policy::round_robin;
	else if (route == "ip-hash") backend_policy_ = route_policy::ip_hash;
	else if ((route == "lru") || (route == "least-recently-used")) backend_policy_ = route_policy::lru;
	else throw std::runtime_error("unknown route policy");

	const Json::Value& healchcheck_cfg = config["healthcheck"];
	if (!healchcheck_cfg.isNull())
	{
		settings.healthcheck.enabled = true;
		settings.healthcheck.timeout = float_seconds{healchcheck_cfg.get("timeout",
						settings.timeout.count()).as< double >()};
		settings.healthcheck.retry_after = float_seconds{healchcheck_cfg.get("retry_after",
						settings.healthcheck.timeout.count()).as< double >()};
	}

	const Json::Value& addr_obj = config["address"];
	if (addr_obj.isNull())
		throw std::runtime_error("no backend address");
	if (addr_obj.isString())
	{
		backends_.resize(1, settings);
		backends_.front().host = addr_obj.asString();
	}
	else if (addr_obj.isArray())
	{
		backends_.resize(addr_obj.size(), settings);
		for (int i = 0; static_cast< std::size_t >(i) < addr_obj.size(); i++)
		{
			backends_[i].host = addr_obj[i].asString();
			backends_[i].id = i;
		}
	}
	else
	{
		throw std::runtime_error("address in service configuration must be a string or an array of strings");
	}

	connections_.init([this](std::vector< connection >& conns, std::size_t thread_id)
	{
		conns.reserve(backends_.size());
		for (std::size_t i = 0; i < backends_.size(); i++)
		{
			conns.emplace_back(backends_[i]);
		}
	});
}

void api::gateway::service::redirect(const api::request_t& req, api::response_callback&& callback, bool as_is)
{
	if (!exists())
	{
		callback(responses::instance().k421_service_down);
		return;
	}
	redirect(req, as_is, proxy_callback{std::move(callback)});
}
