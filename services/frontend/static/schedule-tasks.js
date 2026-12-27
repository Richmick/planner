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
				settings: new Map(Object.entries(data?.settings ?? {})),
				placements: new Map(Object.entries(data?.placements ?? {}))
			};
		} catch {
			return { tasks: [], settings: new Map(), placements: new Map() };
		}
	}

	function eventTasks(event) {
		if (event?.event_id == null) return [];
		const prefix = `event:${event.event_id}`;
		const name = event.name || "Задача";
		const tasks = [];
		const slots = Array.isArray(event.scheduled) ? event.scheduled : [];
		for (const [index, slot] of slots.entries()) {
			const start = parseTime(slot?.start);
			const end = parseTime(slot?.end);
			if (start && end && end > start) {
				tasks.push({ key: `${prefix}:${index}`, name, interval: { start, end }, finished: event.finished });
			}
		}
		if (!tasks.length) tasks.push({ key: `${prefix}:0`, name, interval: null, finished: event.finished });
		return tasks.map((task) => ({ ...task, event }));
	}

	window.scheduleTasks = (setStatus) => {
		const keyForUser = () => "planner.schedule." + (localStorage.getItem("user-id") || "guest");
		let storageKey = keyForUser();
		const { tasks: localTasks, settings, placements } = readState(storageKey);

		function switchUser() {
			if (storageKey === keyForUser()) return false;
			storageKey = keyForUser();
			const next = readState(storageKey);
			localTasks.splice(0, localTasks.length, ...next.tasks);
			for (const [current, saved] of [[settings, next.settings], [placements, next.placements]]) {
				current.clear();
				for (const [key, value] of saved) current.set(key, value);
			}
			return true;
		}

		function persist() {
			try {
				localStorage.setItem(storageKey, JSON.stringify({
					tasks: localTasks,
					settings: Object.fromEntries(settings),
					placements: Object.fromEntries(placements)
				}));
			} catch {
				setStatus("Расстановка не сохранилась. Браузер не разрешил запись.", true);
			}
		}

		function duration(task, rules = settings.get(task.key)) {
			if (rules?.minutes && !task.finished && !task.event?.restrictions?.fixed) return rules.minutes * minute;
			return task.interval ? task.interval.end - task.interval.start : 30 * minute;
		}

		function locked(task) {
			return task.finished || task.event?.restrictions?.fixed || settings.get(task.key)?.fixed;
		}

		function bounds(task, rules = settings.get(task.key)) {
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
			for (const { id, name } of localTasks) tasks.push({ key: `local:${id}`, name, local: true, interval: null });
			return new Map(tasks.map((task) => [task.key, task]));
		}

		function removeTask(task) {
			if (task.local) {
				const index = localTasks.findIndex(({ id }) => "local:" + id === task.key);
				if (index === -1) return;
				localTasks.splice(index, 1);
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
			persist();
		}

		return {
			settings, placements, localTasks, persist, switchUser, removeTask, collectTasks,
			duration, locked, bounds, fits, effectiveInterval
		};
	};
	window.scheduleTasks.parseTime = parseTime;
})();
