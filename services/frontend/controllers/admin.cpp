#include "admin.hpp"

api::frontend::ctrl::admin::admin()
{
	sessid_key = drogon::app().getCustomConfig().get("session_cookie_key", "sessid").asString();
}
void api::frontend::ctrl::admin::initPathRouting()
{
	ADD_METHOD_TO(admin::load_test, "/admin/load-test-pannel", drogon::Get);
}

void api::frontend::ctrl::admin::load_test(const api::request_t& req, api::response_callback&& callback)
{
	drogon::HttpViewData data;
	data.insert("sessid", req->getCookie(sessid_key));
	callback(drogon::HttpResponse::newHttpViewResponse("views/admin/load_test_pannel.csp", data));
}
