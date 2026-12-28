FROM richmick/drogon-builder:v0 AS builder

COPY --parents ./services/ ./common/ ./cmake/ ./tests/ ./CMakeLists.txt /app/src/
RUN cmake -G Ninja -S /app/src -B /app/build -DCMAKE_INSTALL_PREFIX=/app/install -DCMAKE_BUILD_TYPE=Release -DPLANNER_SKIP_BUILD_COPIES=ON \
	&& cmake --build /app/build/ --parallel \
	&& cmake --install /app/build/ --config Release --component bin


FROM ubuntu:latest AS runner

RUN apt-get update \
	&& apt-get install -y --no-install-recommends \
		ca-certificates libjsoncpp26 libpq5 libsodium23 libsqlite3-0 \
		libssl3t64 tzdata uuid zlib1g libbrotli1 libmariadb3 libhiredis1.1.0 \
	&& rm -rf /var/lib/apt/lists/*

RUN groupadd -g 1001 appservice && useradd -m -u 1001 -g appservice appservice
RUN mkdir -p /app/lib/planner/ /app/lib/planner/logs/ /app/lib/planner/sha/ \
	/app/lib/planner/ssl/ /app/lib/planner/static/ \
	&& chown -R appservice:appservice /app
USER appservice
WORKDIR /app/bin

FROM runner AS gateway

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-gateway ./
ENTRYPOINT ["/app/bin/planner-gateway"]


FROM runner AS frontend

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-frontend ./
ENTRYPOINT ["/app/bin/planner-frontend"]


FROM runner AS users

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-users ./
ENTRYPOINT ["/app/bin/planner-users"]


FROM runner AS calendars

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-calendars ./
ENTRYPOINT ["/app/bin/planner-calendars"]


FROM runner AS scheduler

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-scheduler ./
ENTRYPOINT ["/app/bin/planner-scheduler"]


FROM runner AS notifier

COPY --from=builder --chown=appservice:appservice /app/install/bin/planner-notifier ./
ENTRYPOINT ["/app/bin/planner-notifier"]
