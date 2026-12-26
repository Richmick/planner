const assert = require("node:assert/strict");
const test = require("node:test");
const { readFileSync } = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function panel(getJson) {
	const document = new EventTarget();
	const window = new EventTarget();
	const storage = new Map([["user-id", "42"]]);
	const localStorage = {
		getItem: key => storage.get(key) ?? null,
		setItem: (key, value) => storage.set(key, String(value))
	};
	const details = new EventTarget();
	const counter = { setAttribute() {} };
	const inbox = {
		children: [],
		get firstElementChild() { return this.children[0]; },
		replaceChildren() { this.children = []; },
		insertBefore(node, anchor) {
			this.children.splice(anchor ? this.children.indexOf(anchor) : this.children.length, 0, node);
		}
	};
	document.getElementById = id => ({ inbox, "notification-tools": details, "inbox-count": counter })[id];
	document.createElement = () => ({ dataset: {}, append() {} });
	let tick;
	const source = readFileSync(path.join(__dirname, "../../services/frontend/static/notifications.js"), "utf8");
	vm.runInNewContext(source, {
		document, window, localStorage, location: {},
		setTimeout(fn) { tick = fn; }, clearTimeout() { tick = null; }
	});
	window.initNotifications({
		getJson, createText: () => ({}), setFeedback() {}, describeError: error => { throw error; }
	});
	return { window, document, storage, details, inbox, counter, tick: () => tick };
}

const settle = () => new Promise(resolve => setImmediate(resolve));

test("polling adds new entries without replacing existing cards and opening marks them seen", async () => {
	const entries = [{ id: "1", event: "schedule-change", change: "insert", calendar_id: 7 }];
	const ui = panel(async () => entries);
	await settle();
	const first = ui.inbox.firstElementChild;
	entries.unshift({ ...entries[0], id: "2" });
	await ui.tick()();
	assert.equal(ui.inbox.children[1], first);
	assert.equal(ui.counter.textContent, "2");
	ui.details.open = true;
	ui.details.dispatchEvent(new Event("toggle"));
	await settle();
	assert.equal(ui.counter.hidden, true);
	assert.equal(ui.storage.get("notifications-seen-42"), "2");
});

test("hidden tabs pause polling and late responses cannot restore a previous session", async () => {
	let resolve;
	const ui = panel(() => new Promise(done => { resolve = done; }));
	ui.document.hidden = true;
	ui.document.dispatchEvent(new Event("visibilitychange"));
	resolve([]);
	await settle();
	assert.equal(ui.tick(), null);
	ui.document.hidden = false;
	ui.document.dispatchEvent(new Event("visibilitychange"));
	ui.storage.delete("user-id");
	ui.window.dispatchEvent(new Event("session-ended"));
	resolve([{ id: "3", event: "schedule-change" }]);
	await settle();
	assert.equal(ui.inbox.children.length, 0);
	assert.equal(ui.counter.hidden, true);
	assert.equal(ui.tick(), null);
});
