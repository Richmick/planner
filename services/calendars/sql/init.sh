#!/bin/sh

psql -X -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB" <<'EOSQL'
\getenv service_password CALENDARS_PASSWORD

CREATE ROLE "CalendarsService" WITH
	LOGIN
	PASSWORD :'service_password'
	NOSUPERUSER
	NOCREATEDB
	NOCREATEROLE
	INHERIT
	NOREPLICATION
	NOBYPASSRLS
	CONNECTION LIMIT -1;

CREATE DATABASE calendars WITH
	OWNER = "CalendarsService"
	ENCODING = 'UTF8'
	CONNECTION LIMIT = -1;

\connect calendars
SET ROLE "CalendarsService";
\i /schemas/calendars.sql
EOSQL
