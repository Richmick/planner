const assert = require("node:assert/strict");
const test = require("node:test");
const { readFileSync } = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function planner() {
	const window = {};
	const localStorage = { getItem: () => null };
	for (const file of ["schedule-tasks.js", "schedule-plan.js"]) {
		const source = readFileSync(path.join(__dirname, "../../services/frontend/static", file), "utf8");
		vm.runInNewContext(source, { window, localStorage });
	}
	const model = window.scheduleTasks();
	const range = { start: new Date("2030-01-02T10:00Z"), end: new Date("2030-01-02T11:00Z") };
	return {
		model,
		plan: (tasks, redistribute = false) => window.planTasks(tasks, range, model, redistribute)
	};
}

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
