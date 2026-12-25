set(calendars_dir "${CMAKE_CURRENT_SOURCE_DIR}/../services/calendars")
add_executable(planner-calendars-tests
	"calendars/queries.cpp"
	"calendars/schedule.cpp"
	"${calendars_dir}/scheduler/ruz_schedule.cpp"
)
get_target_property(calendars_std planner-calendars CXX_STANDARD)
set_target_properties(planner-calendars-tests PROPERTIES
	CXX_STANDARD ${calendars_std}
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
)
target_include_directories(planner-calendars-tests PRIVATE "${calendars_dir}")
target_link_libraries(planner-calendars-tests PRIVATE Drogon::Drogon)
if (pg_FOUND AND TARGET PostgreSQL::PostgreSQL)
	target_link_libraries(planner-calendars-tests PRIVATE PostgreSQL::PostgreSQL)
endif()
add_test(NAME calendars COMMAND planner-calendars-tests)

find_program(NODE_EXECUTABLE NAMES node nodejs)
if (NODE_EXECUTABLE)
	add_test(NAME frontend COMMAND "${NODE_EXECUTABLE}" --test
		WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/frontend")
else()
	message(STATUS "Node.js not found, skipping frontend tests")
endif()
