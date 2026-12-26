#include "controllers/inbox.hpp"

int main(int argc, const char* const* argv)
{
	if (argc > 2)
	{
		LOG_FATAL << "Expected planner-notifier [config]";
		return 1;
	}
	try
	{
		drogon::app().loadConfigFile(argc > 1 ? argv[1] : "../lib/planner/config/notifier.json");
		drogon::app().registerBeginningAdvice(api::notifier::init_database);
		drogon::app().run();
	}
	catch (const std::exception& error)
	{
		LOG_FATAL << "Notifier failed: " << error.what();
		return 2;
	}
}
