option(PLANNER_TEST_POSTGRESQL "Run calendar integration tests with a temporary PostgreSQL cluster" OFF)

find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
if (NOT Python3_Interpreter_FOUND)
	message(WARNING "Python 3.8 or newer not found, skipping integration tests")
	return()
endif()

function(add_planner_integration_test name)
	add_test(NAME "${name}" COMMAND "${Python3_EXECUTABLE}" -B
		"${CMAKE_CURRENT_SOURCE_DIR}/test_planner.py" "$<TARGET_FILE_DIR:planner-gateway>" ${ARGN})
	set_tests_properties("${name}" PROPERTIES LABELS integration TIMEOUT 120)
endfunction()

add_planner_integration_test(integration_sqlite)
add_custom_target(check-integration-sqlite
	COMMAND "${CMAKE_CTEST_COMMAND}" -C "$<CONFIG>" -R "^integration_sqlite$" --output-on-failure
	DEPENDS planner-gateway planner-users planner-calendars planner-scheduler planner-frontend planner-notifier
	WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
	USES_TERMINAL
	VERBATIM
)
if (PLANNER_TEST_POSTGRESQL)
	add_planner_integration_test(integration_postgresql --postgres)
endif()
