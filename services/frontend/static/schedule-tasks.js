(() => {
	const minute = 60_000;
	const parseTime = (value) => {
		if (typeof value !== "string") return null;
		const date = new Date(value);
		return Number.isNaN(date.getTime()) ? null : date;
	};

	function readState(key) {
		try {
			const data = JSON.parse(localStorage.getItem(key));
			return {
				tasks: (data?.tasks ?? []).filter((task) => typeof task?.id === "string" && typeof task.name === "string"),
				revisions: new Map(Object.entries(data?.revisions ?? {})),
				settings: new Map(Object.entries(data?.settings ?? {})),
				placements: new Map(Object.entries(data?.placements ?? {}))
			};
		} catch {
			return { tasks: [], revisions: new Map(), settings: new Map(), placements: new Map() };
		}
	}

	function localInput(value) {
		const date = parseTime(value);
		if (!date) return "";
		return new Date(date.getTime() - date.getTimezoneOffset() * minute).toISOString().slice(0, 16);
	}

	function eventTasks(event) {
		if (event?.event_id == null) return [];
		const prefix = `event:${event.event_id}`;
		const keyFor = (index) => event.client_id ? "local:" + event.client_id : `${prefix}:${index}`;
		const name = event.name || "Задача";
		if (event.planner?.slots?.length) {
			return event.planner.slots.map(({ start, minutes, fixed, after, before }, index) => {
				const date = parseTime(start);
				return {
					key: keyFor(index), name, event, finished: event.finished,
					interval: date ? { start: date, end: new Date(date.getTime() + minutes * minute) } : null,
					rules: { minutes, fixed, after: localInput(after), before: localInput(before) }
				};
			});
		}
		const tasks = [];
		const slots = Array.isArray(event.scheduled) ? event.scheduled : [];
		for (const [index, slot] of slots.entries()) {
			const start = parseTime(slot?.start);
			const end = parseTime(slot?.end);
			if (start && end && end > start) {
				tasks.push({ key: keyFor(index), name, interval: { start, end }, finished: event.finished });
			}
		}
		if (!tasks.length) tasks.push({ key: keyFor(0), name, interval: null, finished: event.finished });
		return tasks.map((task) => ({ ...task, event }));
	}

	window.scheduleTasks = (setStatus) => {
		const keyForUser = () => "planner.schedule." + (localStorage.getItem("user-id") || "guest");
		let storageKey = keyForUser();
		const { tasks: localTasks, settings, placements, revisions } = readState(storageKey);

		function switchUser() {
			if (storageKey === keyForUser()) return false;
			storageKey = keyForUser();
			const next = readState(storageKey);
			localTasks.splice(0, localTasks.length, ...next.tasks);
			for (const [current, saved] of [[revisions, next.revisions], [settings, next.settings], [placements, next.placements]]) {
				current.clear();
				for (const [key, value] of saved) current.set(key, value);
			}
			return true;
		}

		function persist() {
			try {
				localStorage.setItem(storageKey, JSON.stringify({
					tasks: localTasks,
					revisions: Object.fromEntries(revisions),
					settings: Object.fromEntries(settings),
					placements: Object.fromEntries(placements)
				}));
			} catch {
				setStatus("Расстановка не сохранилась. Браузер не разрешил запись.", true);
			}
		}

		const rulesFor = (task) => settings.get(task.key) ?? task.rules;

		function duration(task, rules = rulesFor(task)) {
			if (rules?.minutes && !task.finished && !task.event?.restrictions?.fixed) return rules.minutes * minute;
			return task.interval ? task.interval.end - task.interval.start : 30 * minute;
		}

		function locked(task) {
			return task.finished || task.event?.restrictions?.fixed || rulesFor(task)?.fixed;
		}

		function bounds(task, rules = rulesFor(task)) {
			const earliest = parseTime(task.event?.start_after);
			const latest = parseTime(task.event?.finish_before);
			const finish = Math.min(latest?.getTime() ?? Infinity, parseTime(rules?.before)?.getTime() ?? Infinity);
			return {
				min: Math.max(earliest?.getTime() ?? -Infinity, parseTime(rules?.after)?.getTime() ?? -Infinity),
				finish,
				max: finish - duration(task, rules)
			};
		}

		function fits(task, start, rules) {
			const { min, max } = bounds(task, rules);
			return start >= min && start <= max;
		}

		function effectiveInterval(task) {
			if (task.finished || task.event?.restrictions?.fixed) return task.interval;
			const placement = placements.get(task.key);
			if (placement === null) return null;
			const start = parseTime(placement) ?? task.interval?.start;
			if (!start || !fits(task, start)) return task.interval;
			return { start, end: new Date(start.getTime() + duration(task)) };
		}

		function collectTasks(activeEvents, datedEvents) {
			const events = new Map();
			for (const event of [...activeEvents, ...datedEvents]) events.set(event?.event_id, event);
			const tasks = Array.from(events.values()).flatMap(eventTasks);
			const uploaded = new Set(tasks.map((task) => task.event.client_id));
			for (const { id, name } of localTasks) {
				if (!uploaded.has(id)) tasks.push({ key: "local:" + id, name, local: true, interval: null });
			}
			return new Map(tasks.map((task) => [task.key, task]));
		}

		function removeTask(task) {
			if (task.local || task.event.client_id) {
				const index = localTasks.findIndex(({ id }) => "local:" + id === task.key);
				if (index !== -1) localTasks.splice(index, 1);
				placements.delete(task.key);
				settings.delete(task.key);
			} else {
				const id = task.event.event_id;
				for (const store of [placements, settings]) {
					for (const key of store.keys()) {
						if (key.startsWith("event:" + id + ":")) store.delete(key);
					}
				}
			}
			if (task.event) revisions.delete(String(task.event.event_id));
			persist();
		}

		return {
			settings, placements, revisions, localTasks, persist, switchUser, removeTask, collectTasks,
			rulesFor, duration, locked, bounds, fits, effectiveInterval
		};
	};
	window.scheduleTasks.parseTime = parseTime;
})();
