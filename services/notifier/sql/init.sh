#!/bin/sh

psql -X -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB" <<'EOSQL'
\getenv service_password NOTIFICATIONS_PASSWORD

CREATE ROLE "NotifierService" WITH
	LOGIN
	PASSWORD :'service_password'
	NOSUPERUSER
	NOCREATEDB
	NOCREATEROLE
	INHERIT
	NOREPLICATION
	NOBYPASSRLS
	CONNECTION LIMIT -1;

CREATE DATABASE notifications WITH
	OWNER = "NotifierService"
	ENCODING = 'UTF8'
	CONNECTION LIMIT = -1;

\connect notifications
SET ROLE "NotifierService";
\i /schemas/notifications.sql
EOSQL
