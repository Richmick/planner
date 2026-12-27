cmake_minimum_required(VERSION 3.10)
project(planner-notifier LANGUAGES CXX)

setup_cpp_std(Notifier 20)
if (NOT DEFINED PLANNER_RUNTIME_LIB_DIRECTORY)
	set(PLANNER_RUNTIME_LIB_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/lib/planner")
endif()

find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto)
add_executable(planner-notifier
	main.cpp
	controllers/inbox.cpp
	controllers/inbox.hpp
	controllers/devices.cpp
	push/oauth.cpp
	push/oauth.hpp
	push/fcm.cpp
	push/fcm.hpp
	push/queue.cpp
	push/queue.hpp
)
if (MSVC)
	target_compile_options(planner-notifier PRIVATE /utf-8)
endif()
set_target_properties(planner-notifier PROPERTIES
	CXX_STANDARD ${PLANNER_NOTIFIER_CXX_STANDARD}
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	RUNTIME_OUTPUT_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}"
)
target_link_libraries(planner-notifier PRIVATE Drogon::Drogon plannerlib OpenSSL::Crypto)
if (pg_FOUND AND TARGET PostgreSQL::PostgreSQL)
	target_link_libraries(planner-notifier PRIVATE PostgreSQL::PostgreSQL)
endif()

if (NOT PLANNER_SKIP_BUILD_COPIES)
	add_custom_command(TARGET planner-notifier POST_BUILD
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${PLANNER_RUNTIME_LIB_DIRECTORY}/db"
		COMMAND "${CMAKE_COMMAND}"
			"-DSOURCE=${PLANNER_CONFIG_DIRECTORY}/notifier.json"
			"-DDESTINATION=${PLANNER_RUNTIME_LIB_DIRECTORY}/config/notifier.json"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/copy_if_newer.cmake"
		VERBATIM
	)
endif()

if (PLANNER_INSTALL AND NOT CMAKE_SKIP_INSTALL_RULES)
	install(TARGETS planner-notifier RUNTIME DESTINATION "${INSTALL_PLANNER_BIN_DIR}" COMPONENT bin)
	install(FILES "${PLANNER_CONFIG_DIRECTORY}/notifier.json"
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config" COMPONENT cfg)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/db")
endif()
