cmake_minimum_required(VERSION 3.10)

project("planner-calendars"
	DESCRIPTION "Calendar data service for Planner application"
	VERSION 0.2.0
	LANGUAGES CXX
)

string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" is_top_level_project)
if (is_top_level_project)
	find_package(Drogon CONFIG REQUIRED)
	list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
	include(set_language)
	add_subdirectory("../../common/" "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

setup_cpp_std(Calendars 20)

if (NOT DEFINED PLANNER_RUNTIME_OUTPUT_DIRECTORY)
	set(PLANNER_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/service-executables")
endif()
if (NOT DEFINED PLANNER_RUNTIME_LIB_DIRECTORY)
	set(PLANNER_RUNTIME_LIB_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/lib/planner")
endif()
if (NOT DEFINED PLANNER_CONFIG_DIRECTORY)
	set(PLANNER_CONFIG_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../config")
endif()

add_executable("${PROJECT_NAME}")
set_target_properties("${PROJECT_NAME}" PROPERTIES
	CXX_STANDARD ${PLANNER_CALENDARS_CXX_STANDARD}
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	RUNTIME_OUTPUT_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}"
)
target_include_directories("${PROJECT_NAME}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries("${PROJECT_NAME}" PRIVATE Drogon::Drogon plannerlib)
if (pg_FOUND AND TARGET PostgreSQL::PostgreSQL)
	target_link_libraries("${PROJECT_NAME}" PRIVATE PostgreSQL::PostgreSQL)
endif()
target_sources("${PROJECT_NAME}" PRIVATE
	"main.cpp"

	"controllers/calendars_ctrl.cpp"
	"controllers/calendar_sources.cpp"
	"controllers/calendar_events.cpp"
	"controllers/personal_events.cpp"
	"controllers/event_schedule.cpp"
	"controllers/calendar_access.cpp"
	"controllers/calendar_notifications.cpp"
	"controllers/controller_utils.cpp"

	"plugins/ruz/model.cpp"
	"plugins/ruz/model.hpp"
	"plugins/ruz/poller.cpp"
	"plugins/ruz/schedule.cpp"
	"plugins/ruz/sync.cpp"
	"plugins/ruz/parsing.cpp"
	"plugins/ruz/store.cpp"
	"plugins/ruz/client.cpp"
	"plugins/ruz/poller.hpp"

	"plugins/outbox/notifications.cpp"
	"plugins/outbox/notifications.hpp"
)

if (NOT PLANNER_SKIP_BUILD_COPIES)
	add_custom_command(TARGET "${PROJECT_NAME}" POST_BUILD
		COMMAND "${CMAKE_COMMAND}"
			"-DSOURCE=${PLANNER_CONFIG_DIRECTORY}/calendars.json"
			"-DDESTINATION=${PLANNER_RUNTIME_LIB_DIRECTORY}/config/calendars.json"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/copy_if_newer.cmake"
		COMMAND "${CMAKE_COMMAND}"
			"-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/calendars.sqlite"
			"-DDESTINATION=${PLANNER_RUNTIME_LIB_DIRECTORY}/db/calendars.sqlite"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/copy_if_newer.cmake"
		COMMAND "${CMAKE_COMMAND}" -E make_directory
			"${PLANNER_RUNTIME_LIB_DIRECTORY}/logs"
		VERBATIM
	)
endif()

# Install script

if (PLANNER_INSTALL AND NOT CMAKE_SKIP_INSTALL_RULES)
	install(TARGETS "${PROJECT_NAME}"
		RUNTIME DESTINATION "${INSTALL_PLANNER_BIN_DIR}" COMPONENT bin
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config")
	install(FILES
		"${PLANNER_CONFIG_DIRECTORY}/calendars.json"
		COMPONENT cfg
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config"
	)
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/calendars.sqlite"
		COMPONENT db
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/db"
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/logs")
endif()
