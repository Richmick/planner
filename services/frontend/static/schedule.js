(() => {
	const minutesPerDay = 24 * 60;
	const minute = 60_000;
	const weekday = new Intl.DateTimeFormat("ru-RU", { weekday: "short" });
	const dayLabel = new Intl.DateTimeFormat("ru-RU", { weekday: "long", day: "numeric", month: "long" });
	const periodLabel = new Intl.DateTimeFormat("ru-RU", { day: "numeric", month: "long", year: "numeric" });

	const dateKey = (date) => {
		const month = String(date.getMonth() + 1).padStart(2, "0");
		const day = String(date.getDate()).padStart(2, "0");
		return `${date.getFullYear()}-${month}-${day}`;
	};

	const midnight = (date) => {
		const start = new Date(date);
		start.setHours(0, 0, 0, 0);
		return start;
	};

	const addDays = (date, days) => {
		const result = midnight(date);
		result.setDate(result.getDate() + days);
		return result;
	};

	const minutesFromMidnight = (date) => date.getHours() * 60 + date.getMinutes();
	const timeLabel = (minutes) => {
		const hours = String(Math.floor(minutes / 60) % 24).padStart(2, "0");
		return `${hours}:${String(minutes % 60).padStart(2, "0")}`;
	};

	const { parseTime } = window.scheduleTasks;
	const localTime = (day, time) => {
		const date = parseTime(`${day}T${time}`);
		return date && dateKey(date) === day && timeLabel(minutesFromMidnight(date)) === time ? date : null;
	};

	const element = (tag, className, text) => {
		const node = document.createElement(tag);
		if (className) node.className = className;
		if (text !== undefined) node.textContent = text;
		return node;
	};

	function visibleDays(anchor, weekly) {
		if (!weekly) return [anchor];
		const monday = addDays(anchor, -((anchor.getDay() + 6) % 7));
		return Array.from({ length: 7 }, (_, index) => addDays(monday, index));
	}

	function placeInLanes(blocks) {
		blocks.sort((left, right) => left.from - right.from || right.to - left.to);
		let group = [];
		let laneEnds = [];
		let groupEnd = 0;
		const finishGroup = () => {
			for (const block of group) block.lanes = laneEnds.length;
			group = [];
			laneEnds = [];
		};
		for (const block of blocks) {
			if (block.from >= groupEnd) finishGroup();
			const free = laneEnds.findIndex((end) => end <= block.from);
			block.lane = free === -1 ? laneEnds.length : free;
			laneEnds[block.lane] = block.to;
			groupEnd = Math.max(groupEnd, block.to);
			group.push(block);
		}
		finishGroup();
	}

	window.initSchedule = ({ request, getJson, describeError, deleteEvent, onCreate }) => {
		const grid = document.getElementById("schedule-grid");
		const scroll = document.getElementById("schedule-scroll");
		const pool = document.getElementById("schedule-pool-list");
		const poolCount = document.getElementById("schedule-pool-count");
		const status = document.getElementById("schedule-status");
		const period = document.getElementById("schedule-period");
		const weekButton = document.getElementById("schedule-week");
		const dayButton = document.getElementById("schedule-day");
		const taskForm = document.getElementById("schedule-task-form");
		const taskInput = document.getElementById("schedule-task-name");
		const model = window.scheduleTasks(setStatus);
		const { placements, localTasks, locked, effectiveInterval, bounds } = model;
		let weekly = !matchMedia("(max-width: 700px)").matches;
		let anchor = midnight(new Date());
		let datedEvents = [];
		let activeEvents = [];
		let taskIndex = new Map();
		let periodRequest = 0;
		let activeRequest = 0;
		let firstRender = true;
		let renderPending = false;

		const syncStatus = document.getElementById("sync-status");
		const sync = window.scheduleSync({
			model, request, render,
			getEvents: () => [...activeEvents, ...datedEvents],
			addEvent(event) {
				if (!activeEvents.some((item) => item.source_type === "@tasks")) onCreate();
				activeEvents.push(event);
			},
			reload: () => refresh(false),
			report(message) {
				syncStatus.textContent = message;
				syncStatus.hidden = !message;
			}
		});

		function setStatus(message, error = false) {
			status.textContent = message;
			status.hidden = !message;
			status.classList.toggle("error", error);
		}

		function makeCard(task, className, time) {
			const card = element("button", className);
			card.type = "button";
			card.draggable = !locked(task);
			card.classList.toggle("is-fixed", locked(task));
			card.setAttribute("aria-label", [task.name, time, task.finished && "Завершено"].filter(Boolean).join(", "));
			card.dataset.taskKey = task.key;
			card.classList.toggle("is-local", Boolean(task.local));
			card.classList.toggle("is-finished", Boolean(task.finished));
			card.title = time ? `${time} · ${task.name}` : task.name;
			if (locked(task)) card.title += " · Время закреплено";
			if (time) card.append(element("span", "schedule-event-time", time));
			card.append(element("span", "schedule-event-name", task.name));
			return card;
		}

		function dayParts(tasks, day) {
			const endOfDay = addDays(day, 1);
			const blocks = [];
			for (const { task, interval } of tasks) {
				if (!interval || interval.start >= endOfDay || interval.end <= day) continue;
				const from = interval.start <= day ? 0 : minutesFromMidnight(interval.start);
				const to = interval.end >= endOfDay ? minutesPerDay : minutesFromMidnight(interval.end);
				// A short interval can occupy the same wall-clock minute or span a clock adjustment.
				const drawnEnd = Math.min(minutesPerDay, Math.max(from + 20, to));
				blocks.push({ task, from, to: drawnEnd, time: `${timeLabel(from)}–${timeLabel(to)}` });
			}
			placeInLanes(blocks);
			return blocks;
		}

		function makeTrack(day, tasks, isToday) {
			const track = element("div", "schedule-day-track");
			track.dataset.date = dateKey(day);
			track.classList.toggle("is-today", isToday);
			for (const block of dayParts(tasks, day)) {
				const card = makeCard(block.task, "schedule-event", block.time);
				card.classList.toggle("is-compact", block.to - block.from < 45);
				const width = 100 / block.lanes;
				card.style.top = `calc(var(--hour-size) * ${block.from / 60})`;
				card.style.height = `calc(var(--hour-size) * ${(block.to - block.from) / 60})`;
				card.style.left = `calc(${width * block.lane}% + 3px)`;
				card.style.width = `calc(${width}% - 6px)`;
				track.append(card);
			}
			return track;
		}

		function render() {
			if (drag.active()) {
				renderPending = true;
				return;
			}
			renderPending = false;
			taskIndex = model.collectTasks(activeEvents, datedEvents);
			const tasks = Array.from(taskIndex.values(), (task) => ({ task, interval: effectiveInterval(task) }));
			const days = visibleDays(anchor, weekly);
			const today = dateKey(new Date());
			weekButton.setAttribute("aria-pressed", String(weekly));
			dayButton.setAttribute("aria-pressed", String(!weekly));
			period.textContent = weekly ? periodLabel.formatRange(days[0], days.at(-1)) : periodLabel.format(anchor);
			grid.style.setProperty("--days", days.length);
			grid.dataset.view = weekly ? "week" : "day";

			const heading = element("div", "schedule-heading");
			heading.append(element("div", "schedule-corner", "Время"));
			const body = element("div", "schedule-body");
			const hours = element("div", "schedule-hours");
			for (let hour = 0; hour < 24; ++hour) {
				hours.append(element("div", "schedule-hour", timeLabel(hour * 60)));
			}
			body.append(hours);

			for (const day of days) {
				const key = dateKey(day);
				const isToday = key === today;
				const label = element("button", "schedule-day-label");
				label.type = "button";
				label.dataset.date = key;
				label.setAttribute("aria-label", dayLabel.format(day));
				label.classList.toggle("is-today", isToday);
				label.append(element("span", "schedule-weekday", weekday.format(day)));
				label.append(element("span", "schedule-date", day.getDate()));
				heading.append(label);
				body.append(makeTrack(day, tasks, isToday));
			}
			grid.replaceChildren(heading, body);
			range.paint();
			if (firstRender) {
				const hourSize = hours.firstElementChild.getBoundingClientRect().height;
				scroll.scrollTop = 8 * hourSize;
				firstRender = false;
			}

			const freeTasks = tasks.filter(({ interval }) => !interval);
			pool.replaceChildren();
			if (poolCount) poolCount.textContent = freeTasks.length;
			if (!freeTasks.length) pool.append(element("p", "schedule-pool-empty", "Перетащите сюда задачу, чтобы освободить время."));
			for (const { task } of freeTasks) pool.append(makeCard(task, "schedule-pool-task"));
			updateSelection();
		}

		async function loadPeriod(quiet = false) {
			const request = ++periodRequest;
			const writes = sync.writes;
			if (!quiet) {
				datedEvents = [];
				render();
				setStatus("Загрузка расписания…");
			}
			const days = visibleDays(anchor, weekly);
			// The API interprets date filters in Moscow. Include adjacent dates for local-time display.
			const query = new URLSearchParams({
				from: dateKey(addDays(days[0], -1)),
				to: dateKey(addDays(days.at(-1), 1))
			});
			try {
				const events = await getJson(`/api/calendars/events?${query}`);
				if (request !== periodRequest) return;
				if (writes !== sync.writes) return loadPeriod(quiet);
				if (!Array.isArray(events)) throw new SyntaxError("Expected an event array");
				if (quiet && JSON.stringify(datedEvents) === JSON.stringify(events)) return;
				datedEvents = events;
				render();
				if (!quiet) setStatus("");
			} catch (error) {
				if (request !== periodRequest) return;
				if ([401, 403, 419].includes(error.status)) {
					++activeRequest;
					activeEvents = [];
					render();
				}
				setStatus(describeError(error), true);
			}
		}

		async function refreshActive(quiet = false) {
			const request = ++activeRequest;
			const writes = sync.writes;
			try {
				const events = await getJson("/api/calendars/events/active");
				if (request === activeRequest && Array.isArray(events)) {
					if (writes !== sync.writes) return refreshActive(quiet);
					if (quiet && JSON.stringify(activeEvents) === JSON.stringify(events)) return;
					activeEvents = events;
					render();
				}
			} catch (error) {
				if (request === activeRequest) setStatus(describeError(error), true);
			}
		}

		async function refresh(upload = true, quiet = false) {
			await Promise.all([loadPeriod(quiet), refreshActive(quiet)]);
			if (upload) await sync.sync();
		}

		function setView(nextDate, nextWeekly = weekly) {
			anchor = midnight(nextDate);
			weekly = nextWeekly;
			scroll.scrollLeft = 0;
			return loadPeriod();
		}

		function taskFrom(target) {
			const card = target.closest("[data-task-key]");
			return card ? taskIndex.get(card.dataset.taskKey) : null;
		}

		function localStamp(date) {
			return dateKey(date) + "T" + timeLabel(minutesFromMidnight(date));
		}

		function removeTask(task) {
			model.removeTask(task);
			if (!task.local) {
				const id = task.event.event_id;
				activeEvents = activeEvents.filter((item) => item.event_id !== id);
				datedEvents = datedEvents.filter((item) => item.event_id !== id);
				refresh();
			} else render();
		}

		function moveTask(task, start) {
			placements.set(task.key, start?.toISOString() ?? null);
			sync.save();
			render();
			const days = visibleDays(anchor, weekly);
			if (start && (start < days[0] || start >= addDays(days.at(-1), 1))) setView(start);
		}

		function highlight(task) {
			for (const track of grid.querySelectorAll(".schedule-day-track")) {
				track.querySelectorAll(".time-zone").forEach((zone) => zone.remove());
				if (!task) continue;
				const { min, finish } = bounds(task);
				const from = localTime(track.dataset.date, "00:00");
				const to = addDays(from, 1);
				const cut = (time) => {
					if (time <= from) return 0;
					if (time >= to) return 100;
					return minutesFromMidnight(new Date(time)) / minutesPerDay * 100;
				};
				const first = locked(task) ? 100 : cut(min);
				const last = Math.max(first, cut(finish));
				for (const [top, bottom, allowed] of [[0, first, false], [first, last, true], [last, 100, false]]) {
					if (bottom <= top) continue;
					const zone = element("div", "time-zone " + (allowed ? "allowed" : "forbidden"));
					zone.style.top = top + "%";
					zone.style.height = (bottom - top) + "%";
					track.prepend(zone);
				}
			}
		}

		const { chooseTask, updateSelection, resetEditor } = window.scheduleEditor({
			element, dateKey, timeLabel, minutesFromMidnight, localTime,
			getDate: () => anchor, lookup: (key) => taskIndex.get(key),
			model, highlight,
			moveTask, removeTask, deleteEvent, describeError, setStatus,
			save() {
				sync.save();
				render();
			}
		});
		const range = window.scheduleRange({ grid, localStamp, localTime, addDays, minutesFromMidnight, timeLabel });
		function distribute(redistribute) {
			const days = visibleDays(anchor, weekly);
			let period = range.value();
			if (range.visible() && !period) {
				document.getElementById("range-fields").reportValidity();
				return;
			}
			if (!period) {
				const now = new Date();
				const start = new Date(days[0]);
				const end = addDays(days.at(-1), 1);
				if (start < now && now < end) start.setTime(Math.ceil(now / (15 * minute)) * 15 * minute);
				period = { start, end };
			}
			const plan = window.planTasks(taskIndex.values(), period, model, redistribute);
			if (redistribute && plan.skipped.length) {
				setStatus("Не удалось разместить все задачи. Исходное расписание сохранено.", true);
				return;
			}
			if (!plan.placements.size && !plan.skipped.length) {
				setStatus(redistribute ? "В интервале нет подвижных задач, целиком попадающих в него." : "В пуле нет свободных задач.");
				return;
			}
			for (const [key, start] of plan.placements) placements.set(key, start);
			let message = "Распределено задач: " + plan.placements.size + ".";
			if (plan.skipped.length) message += " Не хватило подходящего времени: " + plan.skipped.length + ".";
			setStatus(message);
			sync.save();
			render();
			const first = [...plan.placements.values()].sort()[0];
			if (first) {
				const start = new Date(first);
				if (start < days[0] || start >= addDays(days.at(-1), 1)) setView(start);
				const hourSize = grid.querySelector(".schedule-hour").getBoundingClientRect().height;
				scroll.scrollTop = Math.max(0, start.getHours() - 1) * hourSize;
			}
		}

		document.getElementById("distribute-pool").addEventListener("click", () => distribute(false));
		document.getElementById("range-fields").addEventListener("submit", (event) => {
			event.preventDefault();
			distribute(true);
		});

		const drag = window.scheduleDrag({
			grid, pool, taskFrom, locked, fits: model.fits, localTime, timeLabel, moveTask, highlight,
			finish() {
				updateSelection();
				if (renderPending) render();
			}
		});

		grid.addEventListener("click", (event) => {
			const task = taskFrom(event.target);
			if (task) {
				chooseTask(task, event);
				return;
			}
			const label = event.target.closest(".schedule-day-label");
			if (label && weekly) setView(parseTime(label.dataset.date + "T00:00"), false);
		});
		pool.addEventListener("click", (event) => {
			const task = taskFrom(event.target);
			if (task) chooseTask(task, event);
		});

		taskForm.addEventListener("submit", (event) => {
			event.preventDefault();
			const name = taskInput.value.trim();
			if (!name) return;
			const id = crypto.randomUUID?.() ?? Date.now().toString(36) + Math.random().toString(36).slice(2);
			localTasks.push({ id, name });
			taskForm.reset();
			sync.save();
			render();
		});

		weekButton.addEventListener("click", () => { if (!weekly) setView(anchor, true); });
		dayButton.addEventListener("click", () => { if (weekly) setView(anchor, false); });
		document.getElementById("schedule-prev").addEventListener("click", () => setView(addDays(anchor, weekly ? -7 : -1)));
		document.getElementById("schedule-next").addEventListener("click", () => setView(addDays(anchor, weekly ? 7 : 1)));
		document.getElementById("schedule-today").addEventListener("click", () => setView(new Date()));

		function syncSession() {
			if (!model.switchUser()) return;
			++periodRequest;
			++activeRequest;
			sync.reset();
			activeEvents = [];
			datedEvents = [];
			resetEditor();
			render();
			if (localStorage.getItem("user-id")) refresh();
		}
		window.addEventListener("storage", (event) => {
			if (!event.key || event.key === "user-id") syncSession();
		});
		window.addEventListener("online", () => refresh());
		function checkUpdates() {
			if (document.hidden || !localStorage.getItem("user-id") || drag.active()) return;
			if (!document.querySelector(".schedule-dialog[open]")) refresh(true, true);
		}
		window.addEventListener("focus", checkUpdates);
		window.setInterval(checkUpdates, 30000);
		window.addEventListener("session-ended", syncSession);
		window.addEventListener("session-restored", syncSession);
		refresh();
		return { refresh };
	};
})();
