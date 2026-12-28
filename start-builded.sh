#!/bin/bash

set -e
cd "/app/build/service-executables"

"./planner-gateway" &
"./planner-frontend" &
"./planner-users" &
"./planner-notifier" &
"./planner-calendars" &
"./planner-scheduler" &
wait
echo "all services exited"
