cmake_minimum_required(VERSION 3.10)

project("planner-users"
	DESCRIPTION "User profiles service for Planner application"
	VERSION 0.2.0
	LANGUAGES CXX
)

find_package(libsodium CONFIG QUIET)
if (TARGET libsodium::libsodium)
	set(sodium_target libsodium::libsodium)
else()
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(Sodium REQUIRED IMPORTED_TARGET libsodium)
	set(sodium_target PkgConfig::Sodium)
endif()
string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" is_top_level_project)
if (is_top_level_project)
	find_package(Drogon CONFIG REQUIRED)
	add_subdirectory("../../common/")
	list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
	include(set_language)
endif()

# Parameters

setup_cpp_std(Users 23)
if (NOT DEFINED PLANNER_RUNTIME_OUTPUT_DIRECTORY)
	set(PLANNER_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/service-executables")
endif()
if (NOT DEFINED PLANNER_CONFIG_DIRECTORY)
	set(PLANNER_CONFIG_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../config")
endif()

add_executable("${PROJECT_NAME}")
set_target_properties("${PROJECT_NAME}" PROPERTIES
	CXX_STANDARD ${PLANNER_USERS_CXX_STANDARD}
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/service-executables/"
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/service-executables/"
)
target_include_directories("${PROJECT_NAME}" PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries("${PROJECT_NAME}" PRIVATE Drogon::Drogon ${sodium_target} plannerlib)
target_sources("${PROJECT_NAME}" PRIVATE
	"main.cpp"

	"controllers/profiles.cpp"
	"controllers/profile_tools.cpp"
	"controllers/responses.cpp"
	"controllers/profiles.hpp"

	"models/convert.cpp"
	"models/users.hpp"
)

# Dependencies copying

add_custom_command(TARGET "${PROJECT_NAME}" POST_BUILD
	COMMAND "${CMAKE_COMMAND}" -E copy
		"${PLANNER_CONFIG_DIRECTORY}/users.json"
		"${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/config/users.json"
	COMMAND "${CMAKE_COMMAND}" -E copy
		"${CMAKE_CURRENT_SOURCE_DIR}/users.sqlite"
		"${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/db/users.sqlite"
	COMMAND "${CMAKE_COMMAND}" -E make_directory
		"${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/sha"
)

# Install script

if (PLANNER_INSTALL AND NOT CMAKE_SKIP_INSTALL_RULES)
	install(TARGETS "${PROJECT_NAME}"
		RUNTIME DESTINATION "${INSTALL_PLANNER_BIN_DIR}" COMPONENT bin
	)
	install(FILES
		"${PLANNER_CONFIG_DIRECTORY}/users.json"
		COMPONENT cfg
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config"
	)
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/users.sqlite"
		COMPONENT db
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/db"
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/sha")
endif()
