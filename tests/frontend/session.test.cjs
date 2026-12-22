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
	return { storage, request: window.plannerApi.request };
}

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
