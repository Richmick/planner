const assert = require("node:assert/strict");
const test = require("node:test");
const { readFileSync } = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function planner() {
	const window = {};
	const storage = new Map();
	const localStorage = {
		getItem: (key) => storage.get(key) ?? null,
		setItem: (key, value) => storage.set(key, String(value))
	};
	for (const file of ["schedule-tasks.js", "schedule-plan.js", "schedule-sync.js"]) {
		const source = readFileSync(path.join(__dirname, "../../services/frontend/static", file), "utf8");
		vm.runInNewContext(source, { window, localStorage });
	}
	const model = window.scheduleTasks();
	const range = { start: new Date("2030-01-02T10:00Z"), end: new Date("2030-01-02T11:00Z") };
	return {
		model,
		storage,
		scheduleSync: window.scheduleSync,
		plan: (tasks, redistribute = false) => window.planTasks(tasks, range, model, redistribute)
	};
}

test("editing duration changes the end without moving the original or saved start", () => {
	const { model } = planner();
	const task = {
		key: "lesson",
		interval: { start: new Date("2030-01-02T10:00Z"), end: new Date("2030-01-02T11:00Z") }
	};
	model.settings.set(task.key, { minutes: 45 });
	assert.equal(model.effectiveInterval(task).end.toISOString(), "2030-01-02T10:45:00.000Z");
	model.placements.set(task.key, "2030-01-02T23:30Z");
	assert.equal(model.effectiveInterval(task).end.toISOString(), "2030-01-03T00:15:00.000Z");
	assert.equal(task.interval.end.toISOString(), "2030-01-02T11:00:00.000Z");
});

test("a proposed duration is validated before replacing the saved settings", () => {
	const { model } = planner();
	const task = { key: "meeting", event: { start_after: "2030-01-02T10:00Z", finish_before: "2030-01-02T11:00Z" } };
	const start = new Date("2030-01-02T10:00Z");
	model.settings.set(task.key, { minutes: 30 });
	assert.ok(model.fits(task, start, { minutes: 60 }));
	assert.ok(!model.fits(task, start, { minutes: 61 }));
	assert.equal(model.duration(task), 30 * 60_000);
});

test("local limits can narrow the calendar window but cannot move its start earlier", () => {
	const { model } = planner();
	const task = { key: "review", event: { start_after: "2030-01-02T10:00Z" } };
	model.settings.set(task.key, { after: "2030-01-02T09:00Z", before: "2030-01-02T10:45Z" });
	assert.ok(!model.fits(task, new Date("2030-01-02T09:59Z")));
	assert.ok(model.fits(task, new Date("2030-01-02T10:15Z")));
	assert.ok(!model.fits(task, new Date("2030-01-02T10:16Z")));
});

test("finished and server-fixed events ignore stale moves and duration changes", () => {
	const { model } = planner();
	const scheduled = [{ start: "2030-01-02T10:00Z", end: "2030-01-02T11:00Z" }];
	const events = [
		{ event_id: 1, scheduled, finished: true },
		{ event_id: 2, scheduled, restrictions: { fixed: true } }
	];
	const tasks = model.collectTasks([], events);
	assert.equal(tasks.size, 2);
	for (const task of tasks.values()) {
		model.placements.set(task.key, "2030-01-02T12:00Z");
		model.settings.set(task.key, { minutes: 15, fixed: false });
		assert.ok(model.locked(task));
		assert.equal(model.duration(task), 60 * 60_000);
		assert.equal(model.effectiveInterval(task).start.toISOString(), "2030-01-02T10:00:00.000Z");
	}
});

test("the pool keeps tasks that cannot fit while smaller tasks use the remaining gap", () => {
	const { model, plan } = planner();
	const busy = {
		key: "busy",
		interval: { start: new Date("2030-01-02T10:15Z"), end: new Date("2030-01-02T10:45Z") }
	};
	model.settings.set("small", { minutes: 15 });
	const result = plan([busy, { key: "large" }, { key: "small" }]);
	assert.equal(result.placements.size, 1);
	assert.equal(result.placements.get("small"), "2030-01-02T10:00:00.000Z");
	assert.deepEqual(Array.from(result.skipped, (task) => task.key), ["large"]);
});

test("overlapping busy intervals block their entire union, including nested events", () => {
	const { plan } = planner();
	const busy = (key, start, end) => ({ key, interval: { start: new Date(start), end: new Date(end) } });
	const result = plan([
		busy("inner", "2030-01-02T10:05Z", "2030-01-02T10:10Z"),
		busy("outer", "2030-01-02T09:50Z", "2030-01-02T10:20Z"),
		busy("overlap", "2030-01-02T10:15Z", "2030-01-02T10:30Z"),
		{ key: "free" }
	]);
	assert.equal(result.placements.get("free"), "2030-01-02T10:30:00.000Z");
	assert.equal(result.skipped.length, 0);
});

test("deleting an event clears every slot without touching similar event IDs", () => {
	const { model } = planner();
	const event = { event_id: 7, scheduled: [
		{ start: "2030-01-02T10:00Z", end: "2030-01-02T10:15Z" },
		{ start: "2030-01-02T11:00Z", end: "2030-01-02T11:30Z" }
	] };
	const tasks = model.collectTasks([event, { event_id: 70, scheduled: [] }], [event]);
	assert.equal(tasks.size, 3);
	for (const key of tasks.keys()) {
		model.settings.set(key, { minutes: 40 });
		model.placements.set(key, null);
	}
	model.removeTask(tasks.get("event:7:1"));
	assert.deepEqual([...model.settings.keys()], ["event:70:0"]);
	assert.deepEqual([...model.placements.keys()], ["event:70:0"]);
});

test("switching accounts restores each user's pool, placements and duration", () => {
	const { model, storage } = planner();
	storage.set("user-id", "12");
	model.switchUser();
	model.localTasks.push({ id: "a", name: "Review" });
	model.settings.set("local:a", { minutes: 75 });
	model.placements.set("local:a", "2030-01-02T10:00Z");
	model.persist();

	storage.set("user-id", "13");
	model.switchUser();
	assert.equal(model.collectTasks([], []).size, 0);
	assert.equal(model.settings.size, 0);
	assert.equal(model.placements.size, 0);

	storage.set("user-id", "12");
	model.switchUser();
	const task = model.collectTasks([], []).get("local:a");
	assert.equal(task.name, "Review");
	assert.equal(model.effectiveInterval(task).end.toISOString(), "2030-01-02T11:15:00.000Z");
});

test("a task with one possible start takes priority over an unrestricted task", () => {
	const { plan } = planner();
	const limited = { key: "limited", event: { start_after: "2030-01-02T10:30Z", finish_before: "2030-01-02T11:00Z" } };
	const { placements } = plan([{ key: "free" }, limited]);
	assert.equal(placements.keys().next().value, "limited");
	assert.equal(placements.get("limited"), "2030-01-02T10:30:00.000Z");
	assert.equal(placements.get("free"), "2030-01-02T10:00:00.000Z");
});

test("finish limits include the entire task and cannot be relaxed locally", () => {
	const { model } = planner();
	const task = { key: "bounded", event: { finish_before: "2030-01-02T10:30Z" } };
	model.settings.set(task.key, { before: "2030-01-02T12:00Z" });
	assert.ok(model.fits(task, new Date("2030-01-02T10:00Z")));
	assert.ok(!model.fits(task, new Date("2030-01-02T10:01Z")));
});

test("the highlighted window ends at the deadline even when the latest start moves", () => {
	const { model } = planner();
	const task = { key: "meeting", event: { finish_before: "2030-01-02T12:00Z" } };
	model.settings.set(task.key, { minutes: 60 });
	const { finish, max } = model.bounds(task);
	assert.equal(finish, Date.parse("2030-01-02T12:00Z"));
	assert.equal(max, Date.parse("2030-01-02T11:00Z"));
	assert.ok(model.fits(task, new Date(max)));
	assert.ok(!model.fits(task, new Date(max + 60_000)));
});

test("redistribution respects pins and events crossing the selection boundary", () => {
	const { model, plan } = planner();
	model.settings.set("fixed", { fixed: true });
	const tasks = [
		{ key: "fixed", interval: { start: new Date("2030-01-02T10:45Z"), end: new Date("2030-01-02T11:00Z") } },
		{ key: "crossing", interval: { start: new Date("2030-01-02T09:00Z"), end: new Date("2030-01-02T10:15Z") } },
		{ key: "move", interval: { start: new Date("2030-01-02T10:00Z"), end: new Date("2030-01-02T10:30Z") } },
		{ key: "pool" }
	];
	const result = plan(tasks, true);
	assert.equal(result.placements.size, 1);
	assert.equal(result.placements.get("move"), "2030-01-02T10:15:00.000Z");
	assert.equal(model.placements.size, 0);
});

function syncedPlanner(request, events = []) {
	const { model, storage, scheduleSync } = planner();
	storage.set("user-id", "42");
	model.switchUser();
	const notices = [];
	const sync = scheduleSync({
		model, request, getEvents: () => events, addEvent: (event) => events.push(event),
		render() {}, report: (message) => notices.push(message), reload: () => notices.push("reload")
	});
	return { model, storage, sync, events, notices };
}

test("existing local tasks migrate once and retain their settings through a network failure", async () => {
	const calls = [];
	const { model, storage, sync, events, notices } = syncedPlanner(async (url, { method, body }) => {
		calls.push({ method, body });
		if (method === "POST") return { json: async () => ({ event_id: 7, name: body.name, client_id: body.client_id }) };
		if (calls.length === 2) throw new Error("offline");
	});
	const start = "2030-01-02T10:00:00.000Z";
	const key = "local:a";
	model.localTasks.push({ id: "a", name: "Review" });
	model.settings.set(key, { minutes: 45, fixed: true, after: "2030-01-02T09:00Z" });
	model.placements.set(key, start);
	await sync.sync();
	assert.ok(notices.at(-1));
	assert.equal(JSON.parse(storage.get("planner.schedule.42")).placements[key], start);
	await sync.sync();
	assert.deepEqual(calls.map((call) => call.method), ["POST", "PATCH", "PATCH"]);
	assert.equal(calls[2].body.events[0].slots[0].after, "2030-01-02T09:00:00.000Z");
	assert.equal(model.settings.size + model.placements.size + model.localTasks.length, 0);
	const task = model.collectTasks(events, []).get(key);
	assert.ok(model.locked(task));
	assert.equal(model.effectiveInterval(task).end.toISOString(), "2030-01-02T10:45:00.000Z");
});

test("a second move during a save uses the acknowledged revision and keeps pooled slots", async () => {
	const requests = [];
	const initial = { minutes: 30, fixed: false, start: null };
	const event = { event_id: 7, version: 3, planner: { revision: 1, slots: [initial, initial] } };
	const { sync, model } = syncedPlanner(async (url, { body }) => {
		requests.push(body.events[0]);
		if (requests.length === 1) {
			model.placements.set("event:7:1", "2030-01-02T11:00:00.000Z");
			sync.save();
		}
	}, [event]);
	model.placements.set("event:7:1", "2030-01-02T10:00:00.000Z");
	await sync.sync();
	await sync.sync();
	assert.deepEqual(requests.map((change) => change.revision), [1, 2]);
	assert.equal(event.planner.slots[0].start, null);
	assert.equal(event.planner.slots[1].start, "2030-01-02T11:00:00.000Z");
	assert.equal(model.placements.size, 0);
});

test("a stale batch reloads the server schedule instead of retrying against a newer revision", async () => {
	const event = { event_id: 12, version: 1, scheduled: [] };
	const { sync, model, notices } = syncedPlanner(async () => { throw { status: 409 }; }, [event]);
	model.settings.set("event:12:0", { minutes: 50 });
	await sync.sync();
	assert.equal(notices.at(-1), "reload");
	assert.equal(model.settings.size, 0);
	assert.equal(model.revisions.size, 0);
});

test("switching accounts during creation leaves the pending task with its original owner", async () => {
	const { model, storage, events, sync } = syncedPlanner(async () => {
		storage.set("user-id", "43");
		model.switchUser();
		sync.reset();
		return { json: async () => ({ event_id: 5, client_id: "a" }) };
	});
	model.localTasks.push({ id: "a", name: "Review" });
	sync.save();
	await sync.sync();
	assert.equal(events.length, 0);
	assert.equal(model.localTasks.length, 0);
	assert.equal(JSON.parse(storage.get("planner.schedule.42")).tasks.length, 1);
});
