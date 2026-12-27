cmake_minimum_required(VERSION 3.10)

project(planner
	DESCRIPTION "Planner microservice web application"
	VERSION 0.2.1
	LANGUAGES CXX
)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(set_language)
include(GNUInstallDirs)

find_package(Drogon CONFIG REQUIRED)

# Parameters

option(PLANNER_BUILD_INTEGRATION_TESTS "Build planner application tests" ON)
option(PLANNER_BUILD_UNIT_TESTS "Build planner unit tests" ON)
option(PLANNER_INSTALL "Generate planner install target" ON)
set(INSTALL_PLANNER_LIB_DIR "lib/planner" CACHE PATH "Installation directory for cfg, ssl & db files")
set(INSTALL_PLANNER_BIN_DIR "${CMAKE_INSTALL_BINDIR}" CACHE PATH "Installation directory for executables")

set(PLANNER_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/service-executables)
if (NOT DEFINED PLANNER_RUNTIME_LIB_DIRECTORY AND NOT CMAKE_CONFIGURATION_TYPES)
	# Single-config generators put executables directly in service-executables.
	# All services resolve ../lib/planner from the executable directory.
	set(PLANNER_RUNTIME_LIB_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib/planner")
endif()
set(PLANNER_CONFIG_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/config)

if (NOT DEFINED CMAKE_CXX_STANDARD)
	set(PLANNER_CXX_STANDARD 23)
elseif ("${CMAKE_CXX_STANDARD}" LESS 20)
	message(WARNING "Planner: C++20 required - use it over cmake global C++${CMAKE_CXX_STANDARD}")
	set(PLANNER_CXX_STANDARD 20)
else()
	set(PLANNER_CXX_STANDARD ${CMAKE_CXX_STANDARD})
endif()

# Targets

add_subdirectory(common)
#add_subdirectory(external/os-tools)

add_subdirectory(services/gateway)
add_subdirectory(services/frontend)
add_subdirectory(services/users)

add_subdirectory(services/calendars)
add_subdirectory(services/scheduler)
add_subdirectory(services/notifier)

if (PLANNER_BUILD_UNIT_TESTS OR PLANNER_BUILD_INTEGRATION_TESTS)
	enable_testing()
endif()

if (PLANNER_BUILD_UNIT_TESTS)
	add_subdirectory(tests)
endif()

if (PLANNER_BUILD_INTEGRATION_TESTS)
	add_subdirectory(tests/integration)
	add_subdirectory("tests/load-test/loader")
endif()


add_custom_target("build-all" DEPENDS
	planner-gateway
	planner-frontend
	planner-users
	planner-scheduler
	planner-notifier
	planner-calendars
)
if (PLANNER_BUILD_UNIT_TESTS)
	add_dependencies(build-all planner-calendars-tests)
endif()
