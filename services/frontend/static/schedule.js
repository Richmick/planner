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

	const parseTime = (value) => {
		if (typeof value !== "string") return null;
		const date = new Date(value);
		return Number.isNaN(date.getTime()) ? null : date;
	};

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

	function makeDialog() {
		const dialog = element("dialog", "schedule-dialog");
		dialog.setAttribute("aria-labelledby", "schedule-move-title");
		dialog.innerHTML = `
			<form>
				<h2 id="schedule-move-title"></h2>
				<div class="schedule-dialog-fields">
					<label>Дата <input id="schedule-move-date" type="date" required></label>
					<label>Время <input id="schedule-move-time" type="time" required></label>
				</div>
				<p id="task-info" class="task-info"></p>
				<label class="lock-task"><input type="checkbox" id="task-fixed"> Закрепить время</label>
				<div class="schedule-dialog-fields task-limits">
					<label>Начать не раньше <input id="task-after" type="datetime-local"></label>
					<label>Закончить не позже <input id="task-before" type="datetime-local"></label>
				</div>
				<p id="schedule-move-error" class="calendar-feedback error" role="alert" hidden></p>
				<div class="schedule-dialog-actions">
					<button id="schedule-move-save" class="button-primary" type="submit">Запланировать</button>
					<button id="task-settings" type="button">Сохранить настройки</button>
					<button id="schedule-move-pool" type="button">В пул задач</button>
					<button id="schedule-remove-task" class="button-danger" type="button">Удалить задачу</button>
					<button id="schedule-move-cancel" type="button">Отмена</button>
				</div>
			</form>`;
		document.body.append(dialog);
		return dialog;
	}

	window.initSchedule = ({ getJson, describeError, deleteEvent }) => {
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
		const dialog = makeDialog();
		const moveDate = dialog.querySelector("#schedule-move-date");
		const moveTime = dialog.querySelector("#schedule-move-time");
		const fixed = dialog.querySelector("#task-fixed");
		const after = dialog.querySelector("#task-after");
		const before = dialog.querySelector("#task-before");
		const settingsButton = dialog.querySelector("#task-settings");
		const saveButton = dialog.querySelector("#schedule-move-save");
		const moveError = dialog.querySelector("#schedule-move-error");
		const poolButton = dialog.querySelector("#schedule-move-pool");
		const removeButton = dialog.querySelector("#schedule-remove-task");
		const storageKey = "planner.schedule." + (localStorage.getItem("user-id") || "guest");
		const { tasks: localTasks, settings, placements } = readState(storageKey);
		let weekly = !matchMedia("(max-width: 700px)").matches;
		let anchor = midnight(new Date());
		let datedEvents = [];
		let activeEvents = [];
		let taskIndex = new Map();
		let selected = null;
		const selection = new Set();
		const selectButton = document.getElementById("select-tasks");
		const editSelection = document.getElementById("edit-selection");
		let selecting = false;
		let editing = [];
		let periodRequest = 0;
		let activeRequest = 0;
		let firstRender = true;
		let renderPending = false;

		function setStatus(message, error = false) {
			status.textContent = message;
			status.hidden = !message;
			status.classList.toggle("error", error);
		}

		function persist() {
			try {
				localStorage.setItem(storageKey, JSON.stringify({ tasks: localTasks, settings: Object.fromEntries(settings), placements: Object.fromEntries(placements) }));
			} catch {
				setStatus("Расстановка не сохранилась. Браузер не разрешил запись.", true);
			}
		}

		function duration(task) {
			return task.interval ? task.interval.end - task.interval.start : 30 * minute;
		}

		function locked(task) {
			return task.finished || task.event?.restrictions?.fixed || settings.get(task.key)?.fixed;
		}

		function bounds(task, rules = settings.get(task.key)) {
			const earliest = parseTime(task.event?.start_after);
			const latest = parseTime(task.event?.finish_before);
			return {
				min: Math.max(earliest?.getTime() ?? -Infinity, Date.parse(rules?.after) || -Infinity),
				max: Math.min(latest?.getTime() ?? Infinity, Date.parse(rules?.before) || Infinity) - duration(task)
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
			const start = parseTime(placement);
			if (!start || !fits(task, start)) return task.interval;
			return { start, end: new Date(start.getTime() + duration(task)) };
		}

		function collectTasks() {
			const events = new Map();
			for (const event of [...activeEvents, ...datedEvents]) events.set(event?.event_id, event);
			const tasks = Array.from(events.values()).flatMap(eventTasks);
			for (const { id, name } of localTasks) tasks.push({ key: `local:${id}`, name, local: true, interval: null });
			return new Map(tasks.map((task) => [task.key, task]));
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
			taskIndex = collectTasks();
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

		async function loadPeriod() {
			const request = ++periodRequest;
			datedEvents = [];
			render();
			setStatus("Загрузка расписания…");
			const days = visibleDays(anchor, weekly);
			// The API interprets date filters in Moscow. Include adjacent dates for local-time display.
			const query = new URLSearchParams({
				from: dateKey(addDays(days[0], -1)),
				to: dateKey(addDays(days.at(-1), 1))
			});
			try {
				const events = await getJson(`/api/calendars/events?${query}`);
				if (request !== periodRequest) return;
				if (!Array.isArray(events)) throw new SyntaxError("Expected an event array");
				datedEvents = events;
				render();
				setStatus("");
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

		async function refreshActive() {
			const request = ++activeRequest;
			try {
				const events = await getJson("/api/calendars/events/active");
				if (request === activeRequest && Array.isArray(events)) {
					activeEvents = events;
					render();
				}
			} catch {
				// Dated events still work if the optional active-events request fails.
			}
		}

		function refresh() {
			return Promise.all([loadPeriod(), refreshActive()]);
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

		function taskInfo(task) {
			const info = [Math.round(duration(task) / minute) + " мин"];
			if (task.event) info.push("Календарь №" + task.event.calendar_id);
			if (task.finished) info.push("Завершено");
			if (locked(task)) info.push("Время закреплено");
			const { min, max } = bounds(task);
			if (Number.isFinite(min)) info.push("Начало от " + new Date(min).toLocaleString("ru-RU"));
			if (Number.isFinite(max)) info.push("Конец до " + new Date(max + duration(task)).toLocaleString("ru-RU"));
			return info.join(" · ");
		}

		function openTask(task) {
			editing = [task];
			selected = task;
			moveDate.closest(".schedule-dialog-fields").hidden = false;
			fixed.indeterminate = false;
			const interval = effectiveInterval(task);
			const rules = settings.get(task.key);
			dialog.querySelector("#schedule-move-title").textContent = task.name;
			dialog.querySelector("#task-info").textContent = taskInfo(task);
			moveDate.value = dateKey(interval?.start ?? anchor);
			moveTime.value = interval ? timeLabel(minutesFromMidnight(interval.start)) : "09:00";
			fixed.checked = Boolean(locked(task));
			fixed.disabled = Boolean(task.finished || task.event?.restrictions?.fixed);
			after.value = rules?.after ?? "";
			before.value = rules?.before ?? "";
			after.disabled = before.disabled = fixed.disabled;
			moveError.hidden = true;
			removeButton.hidden = !task.local && !task.event?.can_delete;
			settingsButton.hidden = fixed.disabled;
			saveButton.hidden = Boolean(locked(task));
			poolButton.hidden = !interval || locked(task);
			moveDate.disabled = moveTime.disabled = Boolean(locked(task));
			dialog.showModal();
		}

		function fail(message) {
			moveError.textContent = message;
			moveError.hidden = false;
		}

		function validateRules(task, start, rules) {
			const { min, max } = bounds(task, rules);
			if (min > max) return fail("В этом промежутке не хватает времени для задачи.");
			if (rules.fixed && !start) return fail("Сначала назначьте время кнопкой «Запланировать».");
			if (start && !fits(task, start, rules)) return fail("Время задачи выходит за разрешённые границы.");
			return true;
		}

		const changedFields = new Set();
		for (const input of [after, before, fixed]) {
			input.addEventListener("input", () => changedFields.add(input));
		}

		function applySettings(start) {
			const pending = new Map();
			for (const task of editing) {
				const rules = { ...settings.get(task.key) };
				for (const [field, input] of [["fixed", fixed], ["after", after], ["before", before]]) {
					if (editing.length === 1 || changedFields.has(input)) {
						rules[field] = input === fixed ? input.checked : input.value;
					}
				}
				if (!validateRules(task, start ?? effectiveInterval(task)?.start, rules)) {
					if (editing.length > 1) moveError.textContent = task.name + ". " + moveError.textContent;
					return false;
				}
				pending.set(task.key, rules);
			}
			for (const [key, rules] of pending) settings.set(key, rules);
			return true;
		}

		settingsButton.addEventListener("click", () => {
			if (!applySettings()) return;
			dialog.close();
			persist();
			render();
		});

		function selectedTasks() {
			return Array.from(selection, (key) => taskIndex.get(key)).filter(Boolean);
		}

		function updateSelection() {
			for (const key of selection) {
				if (!taskIndex.has(key)) selection.delete(key);
			}
			for (const card of document.querySelectorAll("[data-task-key]")) {
				card.setAttribute("aria-pressed", String(selection.has(card.dataset.taskKey)));
			}
			const tasks = selectedTasks();
			const last = tasks.at(-1);
			selectButton.setAttribute("aria-pressed", String(selecting));
			selectButton.textContent = selecting ? "Готово" : "Выбрать";
			document.getElementById("selection-bar").hidden = !selecting && !last;
			document.getElementById("selection-title").textContent = tasks.length > 1
				? "Выбрано задач: " + tasks.length : last?.name ?? "Выберите задачи";
			document.getElementById("selection-info").textContent = last
				? (tasks.length > 1 ? last.name + " · " : "") + taskInfo(last)
					+ (locked(last) ? "" : " · Зелёный — допустимое начало, красный — запрещённое")
				: "Нажимайте на карточки в расписании или пуле. На клавиатуре можно удерживать Shift.";
			editSelection.disabled = !last || tasks.some((task) => task.finished || task.event?.restrictions?.fixed);
			highlight(last);
		}

		function chooseTask(task, event) {
			if (!selecting && !event.shiftKey) return openTask(task);
			if (selection.has(task.key)) selection.delete(task.key);
			else selection.add(task.key);
			updateSelection();
		}

		function clearSelection() {
			selecting = false;
			selection.clear();
			updateSelection();
		}

		selectButton.addEventListener("click", () => {
			if (selecting) return clearSelection();
			selecting = true;
			updateSelection();
		});
		document.getElementById("clear-selection").addEventListener("click", clearSelection);
		editSelection.addEventListener("click", () => {
			const tasks = selectedTasks();
			if (!tasks.length) return;
			openTask(tasks[0]);
			if (tasks.length === 1) return;
			editing = tasks;
			changedFields.clear();
			dialog.querySelector("#schedule-move-title").textContent = "Настройки задач · " + tasks.length;
			dialog.querySelector("#task-info").textContent = "Изменятся только поля, которые вы отредактируете. Разные даты показаны пустыми.";
			moveDate.closest(".schedule-dialog-fields").hidden = true;
			moveDate.disabled = moveTime.disabled = true;
			saveButton.hidden = poolButton.hidden = removeButton.hidden = true;
			fixed.indeterminate = tasks.some((task) => Boolean(locked(task)) !== fixed.checked);
			if (tasks.some((task) => (settings.get(task.key)?.after ?? "") !== after.value)) after.value = "";
			if (tasks.some((task) => (settings.get(task.key)?.before ?? "") !== before.value)) before.value = "";
			settingsButton.focus();
		});

		function moveTask(task, start) {
			placements.set(task.key, start?.toISOString() ?? null);
			persist();
			render();
		}

		function highlight(task) {
			for (const track of grid.querySelectorAll(".schedule-day-track")) {
				track.querySelectorAll(".time-zone").forEach((zone) => zone.remove());
				if (!task) continue;
				const { min, max } = bounds(task);
				const from = localTime(track.dataset.date, "00:00");
				const to = addDays(from, 1);
				const cut = (time) => {
					if (time <= from) return 0;
					if (time >= to) return 100;
					return minutesFromMidnight(new Date(time)) / minutesPerDay * 100;
				};
				const first = locked(task) ? 100 : cut(min);
				const last = Math.max(first, cut(max));
				for (const [top, bottom, allowed] of [[0, first, false], [first, last, true], [last, 100, false]]) {
					if (bottom <= top) continue;
					const zone = element("div", "time-zone " + (allowed ? "allowed" : "forbidden"));
					zone.style.top = top + "%";
					zone.style.height = (bottom - top) + "%";
					track.prepend(zone);
				}
			}
		}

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
			const plan = window.planTasks(taskIndex.values(), period,
				{ effectiveInterval, bounds, duration, locked }, redistribute);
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
			persist();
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
			grid, pool, taskFrom, locked, fits, localTime, timeLabel, moveTask, highlight,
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

		dialog.querySelector("form").addEventListener("submit", (event) => {
			event.preventDefault();
			if (!selected || editing.length > 1 || locked(selected)) return;
			const start = localTime(moveDate.value, moveTime.value);
			if (!start) {
				moveError.textContent = "Выберите время, которое существует в этот день.";
				moveError.hidden = false;
				return;
			}
			const days = visibleDays(anchor, weekly);
			const task = selected;
			if (!applySettings(start)) return;
			dialog.close();
			moveTask(task, start);
			if (start < days[0] || start >= addDays(days.at(-1), 1)) setView(start);
		});

		poolButton.addEventListener("click", () => {
			const task = selected;
			dialog.close();
			if (task && !locked(task)) moveTask(task, null);
		});
		removeButton.addEventListener("click", async () => {
			const task = selected;
			if (!task || removeButton.disabled) return;
			if (task.local) {
				const index = localTasks.findIndex(({ id }) => "local:" + id === task.key);
				if (index === -1) return;
				localTasks.splice(index, 1);
				placements.delete(task.key);
				settings.delete(task.key);
			} else {
				if (!task.event.can_delete || !confirm("Удалить событие со всеми его интервалами для всех участников календаря?")) return;
				const id = task.event.event_id;
				removeButton.disabled = true;
				try {
					await deleteEvent(id);
				} catch (error) {
					const message = error.status === 403 ? "У вас нет права удалять это событие."
						: error.status === 404 ? "Событие больше недоступно." : describeError(error);
					if (selected === task) {
						moveError.textContent = message;
						moveError.hidden = false;
					} else setStatus(message, true);
					return;
				} finally {
					removeButton.disabled = false;
				}
				activeEvents = activeEvents.filter((item) => item.event_id !== id);
				datedEvents = datedEvents.filter((item) => item.event_id !== id);
				for (const store of [placements, settings]) {
					for (const key of store.keys()) {
						if (key.startsWith("event:" + id + ":")) store.delete(key);
					}
				}
			}
			if (selected === task) dialog.close();
			persist();
			render();
			if (!task.local) refresh();
		});
		dialog.querySelector("#schedule-move-cancel").addEventListener("click", () => dialog.close());
		dialog.addEventListener("close", () => { selected = null; });

		taskForm.addEventListener("submit", (event) => {
			event.preventDefault();
			const name = taskInput.value.trim();
			if (!name) return;
			const id = crypto.randomUUID?.() ?? Date.now().toString(36) + Math.random().toString(36).slice(2);
			localTasks.push({ id, name });
			taskForm.reset();
			persist();
			render();
		});

		weekButton.addEventListener("click", () => { if (!weekly) setView(anchor, true); });
		dayButton.addEventListener("click", () => { if (weekly) setView(anchor, false); });
		document.getElementById("schedule-prev").addEventListener("click", () => setView(addDays(anchor, weekly ? -7 : -1)));
		document.getElementById("schedule-next").addEventListener("click", () => setView(addDays(anchor, weekly ? 7 : 1)));
		document.getElementById("schedule-today").addEventListener("click", () => setView(new Date()));

		refresh();
		return { refresh };
	};
})();
