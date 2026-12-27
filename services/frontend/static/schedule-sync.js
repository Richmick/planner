window.scheduleSync = ({ model, request, getEvents, addEvent, render, reload, report }) => {
	const url = "/api/calendars/events";
	const { localTasks, placements, settings, revisions } = model;
	const user = () => localStorage.getItem("user-id");
	const utc = (value) => value ? new Date(value).toISOString() : null;
	let queue = Promise.resolve();
	let generation = 0;
	let writes = 0;

	function changes() {
		const tasks = model.collectTasks(getEvents(), []);
		const dirty = new Map();
		for (const { key, event } of tasks.values()) {
			if (!event || event.finished || event.restrictions?.fixed || (!settings.has(key) && !placements.has(key))) continue;
			const id = String(event.event_id);
			if (!revisions.has(id)) revisions.set(id, { version: event.version, revision: event.planner?.revision ?? 0 });
			dirty.set(event.event_id, { event_id: event.event_id, ...revisions.get(id), slots: [] });
		}
		const pending = [];
		for (const task of tasks.values()) {
			const change = dirty.get(task.event?.event_id);
			if (!change) continue;
			const rules = model.rulesFor(task);
			change.slots.push({
				start: model.effectiveInterval(task)?.start.toISOString() ?? null,
				minutes: Math.max(1, Math.round(model.duration(task) / 60000)),
				fixed: Boolean(rules?.fixed), after: utc(rules?.after), before: utc(rules?.before)
			});
			pending.push({ key: task.key, settings: settings.get(task.key), placement: placements.get(task.key) });
		}
		return { events: [...dirty.values()], pending };
	}

	function clearPending({ events, pending }) {
		for (const { event_id } of events) revisions.delete(String(event_id));
		for (const saved of pending) {
			if (settings.get(saved.key) === saved.settings) settings.delete(saved.key);
			if (placements.get(saved.key) === saved.placement) placements.delete(saved.key);
		}
		model.persist();
	}

	async function uploadTasks(account, current) {
		for (const task of [...localTasks]) {
			if (!current()) return;
			if (!localTasks.includes(task)) continue;
			let event = getEvents().find((item) => item.client_id === task.id);
			if (!event) {
				const body = { user_id: account, client_id: task.id, name: task.name };
				const response = await request(url, { method: "POST", body });
				const saved = await response.json();
				if (!current()) return;
				++writes;
				if (!localTasks.includes(task)) {
					await request(url + "/" + saved.event_id, { method: "DELETE" });
					continue;
				}
				event = { ...saved, source_type: "@tasks", version: 1, can_delete: true, scheduled: [] };
				addEvent(event);
			}
			localTasks.splice(localTasks.indexOf(task), 1);
			model.persist();
			render();
		}
	}

	async function flush(account, current) {
		if (!current()) return;
		let batch;
		try {
			await uploadTasks(account, current);
			if (!current()) return;
			batch = changes();
			if (batch.events.length) {
				model.persist();
				await request(url, { method: "PATCH", body: { user_id: account, events: batch.events } });
				if (!current()) return;
				++writes;
				const updated = new Map(batch.events.map((change) => [change.event_id, change]));
				for (const event of getEvents()) {
					const change = updated.get(event.event_id);
					if (change) event.planner = { revision: change.revision + 1, slots: change.slots };
				}
				clearPending(batch);
				render();
			}
			report("");
		} catch (error) {
			if (!current()) return;
			if (batch && [400, 403, 404, 409].includes(error.status)) {
				clearPending(batch);
				report(error.status === 409
					? "Расписание изменилось в другой сессии. Проверьте обновлённые данные и повторите действие."
					: "Сервер отклонил изменения. Проверьте доступ и ограничения по времени.");
				reload();
			} else {
				report("Изменения не отправлены. Повторим синхронизацию при восстановлении связи или обновлении страницы.");
			}
		}
	}

	function sync() {
		const account = user();
		const session = generation;
		if (!account) return queue;
		const current = () => generation === session && user() === account;
		queue = queue.then(() => flush(account, current));
		return queue;
	}

	function save() {
		if (user()) changes();
		model.persist();
		sync();
	}

	function reset() {
		++generation;
		++writes;
		report("");
	}

	return { sync, save, reset, get writes() { return writes; } };
};
