cmake_minimum_required(VERSION 3.10)

project("planner-frontend"
	DESCRIPTION "Frontend service for Planner application"
	VERSION 0.2.0
	LANGUAGES CXX
)

string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" is_top_level_project)
if (is_top_level_project)
	find_package(Drogon CONFIG REQUIRED)
	add_subdirectory("../../common/")
	list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
	include(set_language)
endif()

add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>")
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")

# Parameters

setup_cpp_std(Frontend 20)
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
	CXX_STANDARD ${PLANNER_FRONTEND_CXX_STANDARD}
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	RUNTIME_OUTPUT_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}"
)
target_include_directories("${PROJECT_NAME}" PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries("${PROJECT_NAME}" PRIVATE Drogon::Drogon plannerlib)
target_sources("${PROJECT_NAME}" PRIVATE
	"main.cpp"
	"controllers/account.cpp"
	"controllers/account.hpp"
	"controllers/admin.cpp"
	"controllers/admin.hpp"
)
drogon_create_views("${PROJECT_NAME}" "${CMAKE_CURRENT_SOURCE_DIR}/views" "${CMAKE_CURRENT_BINARY_DIR}" TRUE)

# Dependencies copying

if (NOT PLANNER_SKIP_BUILD_COPIES)
	add_custom_command(TARGET "${PROJECT_NAME}" POST_BUILD
		COMMAND "${CMAKE_COMMAND}"
			"-DSOURCE=${PLANNER_CONFIG_DIRECTORY}/frontend.json"
			"-DDESTINATION=${PLANNER_RUNTIME_LIB_DIRECTORY}/config/frontend.json"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/copy_if_newer.cmake"
		COMMAND "${CMAKE_COMMAND}" -E copy_directory
			"${CMAKE_CURRENT_SOURCE_DIR}/static/"
			"${PLANNER_RUNTIME_LIB_DIRECTORY}/static/"
		COMMAND "${CMAKE_COMMAND}" -E make_directory
			"${PLANNER_RUNTIME_LIB_DIRECTORY}/logs"
	)
endif()

# Install script

if (PLANNER_INSTALL AND NOT CMAKE_SKIP_INSTALL_RULES)
	install(TARGETS "${PROJECT_NAME}"
		RUNTIME DESTINATION "${INSTALL_PLANNER_BIN_DIR}" COMPONENT bin
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config")
	install(FILES
		"${PLANNER_CONFIG_DIRECTORY}/frontend.json"
		COMPONENT cfg
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config"
	)
	install(DIRECTORY
		"${CMAKE_CURRENT_SOURCE_DIR}/static/"
		COMPONENT assets
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/static"
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/logs")
endif()
