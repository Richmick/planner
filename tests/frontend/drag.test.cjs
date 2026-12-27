const assert = require("node:assert/strict");
const test = require("node:test");
const { readFileSync } = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function dragFixture({ fixed = false, latestStart = 1440 } = {}) {
	const window = {};
	const document = new EventTarget();
	const preview = { style: {}, remove() {} };
	document.createElement = () => preview;
	const source = readFileSync(path.join(__dirname, "../../services/frontend/static/schedule-drag.js"), "utf8");
	vm.runInNewContext(source, { window, document });

	const grid = new EventTarget();
	const pool = new EventTarget();
	const task = { key: "meeting" };
	const moves = [];
	const dataTransfer = { setData() {} };
	const card = { getBoundingClientRect: () => ({ top: 100 }) };
	const track = {
		dataset: { date: "2030-01-02" },
		getBoundingClientRect: () => ({ top: 20, height: 720 }),
		classList: { toggle() {}, remove() {} },
		append() {}
	};
	grid.closest = (selector) => selector === "[data-task-key]" ? card : track;
	const drag = window.scheduleDrag({
		grid, pool, taskFrom: () => task, locked: () => fixed,
		fits: (_, start) => start.minutes <= latestStart,
		timeLabel: (minutes) => minutes,
		localTime: (date, minutes) => ({ date, minutes }),
		moveTask: (item, start) => moves.push({ item, start }),
		highlight() {}, finish() {}
	});

	function send(type, clientY, target = grid) {
		const event = new Event(type, { cancelable: true });
		Object.assign(event, { clientY, dataTransfer });
		target.dispatchEvent(event);
		return event;
	}
	return { send, drag, task, moves, preview, dataTransfer, pool };
}

test("the preview and drop use the card top even when grabbed near the bottom", () => {
	const { send, moves, preview, task, drag } = dragFixture();
	// 30 px below the top, at 2 minutes per pixel. The pointer is at 11:00.
	send("dragstart", 130);
	send("dragover", 350);
	assert.equal(preview.textContent, 600);
	send("drop", 350);
	assert.deepEqual(moves, [{ item: task, start: { date: "2030-01-02", minutes: 600 } }]);
	assert.equal(drag.active(), false);
});

test("a forbidden drop never moves the task, even after a valid preview", () => {
	const { send, moves, dataTransfer } = dragFixture({ latestStart: 600 });
	send("dragstart", 100);
	send("dragover", 320);
	assert.equal(dataTransfer.dropEffect, "move");
	send("dragover", 328);
	assert.equal(dataTransfer.dropEffect, "none");
	send("drop", 328);
	assert.equal(moves.length, 0);
});

test("a fixed card cannot be dragged back to the pool", () => {
	const { send, moves, pool, drag } = dragFixture({ fixed: true });
	assert.equal(send("dragstart", 100).defaultPrevented, true);
	assert.equal(drag.active(), false);
	send("drop", 0, pool);
	assert.equal(moves.length, 0);
});

test("returning a movable task to the pool clears its start", () => {
	const { send, moves, pool, task } = dragFixture();
	send("dragstart", 115);
	send("drop", 0, pool);
	assert.deepEqual(moves, [{ item: task, start: null }]);
});
