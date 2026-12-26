#pragma once

#include <http_utils.hpp>

namespace api::notifier
{
	void init_push();
	const Json::Value& web_config();
	bool push_enabled();
}
