cmake_minimum_required(VERSION 3.10)

project("planner-load-test-loader"
	DESCRIPTION "DDoS client"
	VERSION 0.0.1
	LANGUAGES CXX
)

string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" is_top_level_project)
if (is_top_level_project)
	find_package(Drogon CONFIG REQUIRED)
	add_subdirectory("../../../common/")
endif()

# Parameters

setup_cpp_std(Loader 23)
if (NOT DEFINED PLANNER_RUNTIME_OUTPUT_DIRECTORY)
	set(PLANNER_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/service-executables")
endif()
if (NOT DEFINED PLANNER_RUNTIME_LIB_DIRECTORY)
	set(PLANNER_RUNTIME_LIB_DIRECTORY "${PLANNER_RUNTIME_OUTPUT_DIRECTORY}/lib/planner")
endif()
if (NOT DEFINED PLANNER_CONFIG_DIRECTORY)
	set(PLANNER_CONFIG_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../../config")
endif()

# Executable

add_executable("${PROJECT_NAME}")
set_target_properties("${PROJECT_NAME}" PROPERTIES
	CXX_STANDARD ${PLANNER_LOADER_CXX_STANDARD}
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
	"plugins/ddos/lifecycle.cpp"
	"plugins/ddos/config_parse.cpp"
	"plugins/ddos/statistics.cpp"
	"plugins/ddos/statistics_io.cpp"
	"plugins/ddos/requests.cpp"
	"plugins/ddos/area.hpp"
	"plugins/ddos/statistics.hpp"
	"plugins/ddos.hpp"
	"controllers/monitor.cpp"
	"controllers/monitor.hpp"
)

# Dependencies copying

if (NOT PLANNER_SKIP_BUILD_COPIES)
	add_custom_command(TARGET "${PROJECT_NAME}" POST_BUILD
		COMMAND "${CMAKE_COMMAND}"
			"-DSOURCE=${PLANNER_CONFIG_DIRECTORY}/load-test.json"
			"-DDESTINATION=${PLANNER_RUNTIME_LIB_DIRECTORY}/config/load-test.json"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/copy_if_newer.cmake"
		COMMAND "${CMAKE_COMMAND}" -E make_directory
			"${PLANNER_RUNTIME_LIB_DIRECTORY}/logs"
		VERBATIM
	)
endif()

# Install script

if (PLANNER_INSTALL AND NOT CMAKE_SKIP_INSTALL_RULES)
	install(TARGETS "${PROJECT_NAME}"
		RUNTIME DESTINATION "${INSTALL_PLANNER_BIN_DIR}" COMPONENT test
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config")
	install(FILES
		"${PLANNER_CONFIG_DIRECTORY}/load-test.json"
		COMPONENT test-cfg
		DESTINATION "${INSTALL_PLANNER_LIB_DIR}/config"
	)
	install(DIRECTORY DESTINATION "${INSTALL_PLANNER_LIB_DIR}/logs")
endif()
