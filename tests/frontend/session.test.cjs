const assert = require("node:assert/strict");
const test = require("node:test");
const { readFileSync } = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function client(fetch) {
	const storage = new Map([["refresh", "first"]]);
	const window = new EventTarget();
	const localStorage = {
		getItem: (key) => storage.get(key) ?? null,
		setItem: (key, value) => storage.set(key, String(value)),
		removeItem: (key) => storage.delete(key)
	};
	const source = readFileSync(path.join(__dirname, "../../services/frontend/static/api.js"), "utf8");
	vm.runInNewContext(source, {
		window, localStorage, fetch, location: new URL("https://planner.test"), URL, AbortSignal, Event, setTimeout
	});
	return { storage, ...window.plannerApi };
}

test("login without remember me removes the previous account's refresh token", () => {
	const { storage, saveSession } = client();
	saveSession({ id: 8, refresh: "new" }, false);
	assert.equal(storage.get("user-id"), "8");
	assert.ok(!storage.has("refresh"));
});

test("login, logout, registration and external requests never start a refresh", async () => {
	const calls = [];
	const { request } = client(async (url) => {
		calls.push(url);
		return new Response(null, { status: 401 });
	});
	const paths = ["/api/login", "/api/logout", "/api/auth/logup", "https://other.test/api/events"];
	for (const url of paths) {
		assert.equal((await request(url, { method: "POST" })).status, 401);
	}
	assert.deepEqual(calls, paths);
});

test("refresh for another user cannot replay a pending delete", async () => {
	const calls = [];
	const { request, storage } = client(async (url) => {
		calls.push(url);
		if (url === "/api/login") return Response.json({ id: 9, refresh: "other" });
		return new Response(null, { status: 401 });
	});
	storage.set("user-id", "8");
	const path = "/api/calendars/events/1";
	assert.equal((await request(path, { method: "DELETE" })).status, 401);
	assert.deepEqual(calls, [path, "/api/login"]);
	assert.ok(!storage.has("refresh"));
	assert.ok(!storage.has("user-id"));
});

test("a late refresh cannot restore a session after logout", async () => {
	const { request, storage, clearSession } = client(async (url) => {
		if (url !== "/api/login") return new Response(null, { status: 401 });
		clearSession();
		return Response.json({ id: 8, refresh: "late" });
	});
	storage.set("user-id", "8");
	const response = await request("/api/calendars/events/active");
	assert.equal(response.status, 401);
	assert.equal(storage.size, 0);
});

test("temporary refresh failures preserve the token for a later request", async () => {
	let attempts = 0;
	const { request, storage } = client(async (url) => {
		if (url === "/api/login") {
			if (++attempts === 1) return new Response(null, { status: 503 });
			return Response.json({ id: 8, refresh: "rotated" });
		}
		return new Response(null, { status: attempts === 2 ? 200 : 401 });
	});
	assert.equal((await request("/api/a")).status, 503);
	assert.equal(storage.get("refresh"), "first");
	assert.equal((await request("/api/a")).status, 200);
	assert.equal(storage.get("refresh"), "rotated");
});

test("a GET with Retry-After retries only once, even if the limit persists", async () => {
	let attempts = 0;
	const { request } = client(async () => {
		++attempts;
		return new Response(null, { status: 429, headers: { "Retry-After": "0" } });
	});
	assert.equal((await request("/api/a")).status, 429);
	assert.equal(attempts, 2);
});

test("a second 419 stops the retry and preserves the original JSON body", async () => {
	const calls = [];
	const { request } = client(async (url, options) => {
		calls.push([url, options.method, options.body]);
		return new Response(null, { status: 419 });
	});
	const path = "/api/calendars/calendars/1/access";
	const body = JSON.stringify({ user_id: 12, access: "r" });
	assert.equal((await request(path, { method: "POST", body })).status, 419);
	assert.deepEqual(calls, [[path, "POST", body], [path, "POST", body]]);
});

test("parallel 401 responses share a single refresh and replay each request once", async () => {
	let logins = 0;
	let calls = 0;
	const { storage, request } = client(async (url, options) => {
		if (url === "/api/login") {
			++logins;
			assert.deepEqual(JSON.parse(options.body), { refresh: "first" });
			return Response.json({ id: 8, refresh: "next" });
		}
		return new Response(null, { status: ++calls <= 2 ? 401 : 200 });
	});
	const results = await Promise.all([request("/api/a"), request("/api/b")]);
	assert.deepEqual(results.map((result) => result.status), [200, 200]);
	assert.equal(logins, 1);
	assert.equal(calls, 4);
	assert.equal(storage.get("refresh"), "next");
});

test("rejected refresh ends the session without retrying the original mutation", async () => {
	const calls = [];
	const { request, storage } = client(async (url) => {
		calls.push(url);
		return new Response(null, { status: url === "/api/login" ? 400 : 401 });
	});
	storage.set("user-id", "8");
	assert.equal((await request("/api/events/1", { method: "DELETE" })).status, 401);
	assert.deepEqual(calls, ["/api/events/1", "/api/login"]);
	assert.equal(storage.size, 0);
});

test("419 retries once and a rate-limited write is left to the user", async () => {
	let calls = 0;
	const { request } = client(async () => new Response(null, {
		status: ++calls === 1 ? 419 : 429, headers: { "Retry-After": "0" }
	}));
	assert.equal((await request("/api/save", { method: "POST" })).status, 429);
	assert.equal(calls, 2);
});
