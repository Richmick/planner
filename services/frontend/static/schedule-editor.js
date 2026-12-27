window.scheduleEditor = ({
	element, dateKey, timeLabel, minutesFromMidnight, localTime, getDate, lookup,
	model, highlight,
	moveTask, removeTask, deleteEvent, describeError, setStatus, save
}) => {
	const { settings, rulesFor, locked, effectiveInterval, duration, bounds, fits } = model;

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
				<label class="task-info">Длительность, мин
					<input id="task-duration" type="number" min="1" step="1" required>
				</label>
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

	const dialog = makeDialog();
	const moveDate = dialog.querySelector("#schedule-move-date");
	const moveTime = dialog.querySelector("#schedule-move-time");
	const fixed = dialog.querySelector("#task-fixed");
	const minutes = dialog.querySelector("#task-duration");
	const after = dialog.querySelector("#task-after");
	const before = dialog.querySelector("#task-before");
	const settingsButton = dialog.querySelector("#task-settings");
	const saveButton = dialog.querySelector("#schedule-move-save");
	const moveError = dialog.querySelector("#schedule-move-error");
	const poolButton = dialog.querySelector("#schedule-move-pool");
	const removeButton = dialog.querySelector("#schedule-remove-task");
	let selected = null;
	const selection = new Set();
	const selectButton = document.getElementById("select-tasks");
	const editSelection = document.getElementById("edit-selection");
	let selecting = false;
	let editing = [];

	function taskInfo(task) {
		const info = [Math.round(duration(task) / 60_000) + " мин"];
		if (task.event) info.push("Календарь №" + task.event.calendar_id);
		if (task.finished) info.push("Завершено");
		if (locked(task)) info.push("Время закреплено");
		const { min, finish } = bounds(task);
		if (Number.isFinite(min)) info.push("Начало от " + new Date(min).toLocaleString("ru-RU"));
		if (Number.isFinite(finish)) info.push("Конец до " + new Date(finish).toLocaleString("ru-RU"));
		return info.join(" · ");
	}

	function openTask(task) {
		editing = [task];
		changedFields.clear();
		minutes.value = Math.max(1, Math.round(duration(task) / 60_000));
		minutes.placeholder = "";
		minutes.required = true;
		selected = task;
		moveDate.closest(".schedule-dialog-fields").hidden = false;
		fixed.indeterminate = false;
		const interval = effectiveInterval(task);
		const rules = rulesFor(task);
		dialog.querySelector("#schedule-move-title").textContent = task.name;
		dialog.querySelector("#task-info").textContent = taskInfo(task);
		moveDate.value = dateKey(interval?.start ?? getDate());
		moveTime.value = interval ? timeLabel(minutesFromMidnight(interval.start)) : "09:00";
		fixed.checked = Boolean(locked(task));
		fixed.disabled = Boolean(task.finished || task.event?.restrictions?.fixed);
		after.value = rules?.after ?? "";
		before.value = rules?.before ?? "";
		minutes.disabled = after.disabled = before.disabled = fixed.disabled;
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
	for (const input of [after, before, fixed, minutes]) {
		input.addEventListener("input", () => changedFields.add(input));
	}

	function applySettings(start) {
		if (!minutes.reportValidity()) return false;
		if (minutes.value && !Number.isSafeInteger(minutes.valueAsNumber * 60_000)) {
			return fail("Укажите допустимую длительность в минутах.");
		}
		const pending = new Map();
		for (const task of editing) {
			const rules = { ...rulesFor(task) };
			if (changedFields.has(minutes) && minutes.value) rules.minutes = minutes.valueAsNumber;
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
		save();
	});

	function selectedTasks() {
		return Array.from(selection, (key) => lookup(key)).filter(Boolean);
	}

	function updateSelection() {
		for (const key of selection) {
			if (!lookup(key)) selection.delete(key);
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
				+ (locked(last) ? "" : " · Задача должна целиком поместиться в зелёную зону")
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
		minutes.required = false;
		if (tasks.some((task) => duration(task) !== duration(tasks[0]))) {
			minutes.value = "";
			minutes.placeholder = "Разная";
		}
		changedFields.clear();
		dialog.querySelector("#schedule-move-title").textContent = "Настройки задач · " + tasks.length;
		dialog.querySelector("#task-info").textContent = "Изменятся только поля, которые вы отредактируете. Разные даты показаны пустыми.";
		moveDate.closest(".schedule-dialog-fields").hidden = true;
		moveDate.disabled = moveTime.disabled = true;
		saveButton.hidden = poolButton.hidden = removeButton.hidden = true;
		fixed.indeterminate = tasks.some((task) => Boolean(locked(task)) !== fixed.checked);
		if (tasks.some((task) => (rulesFor(task)?.after ?? "") !== after.value)) after.value = "";
		if (tasks.some((task) => (rulesFor(task)?.before ?? "") !== before.value)) before.value = "";
		settingsButton.focus();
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
		const task = selected;
		if (!applySettings(start)) return;
		dialog.close();
		moveTask(task, start);
	});

	poolButton.addEventListener("click", () => {
		const task = selected;
		dialog.close();
		if (task && !locked(task)) moveTask(task, null);
	});
	removeButton.addEventListener("click", async () => {
		if (!selected || removeButton.disabled) return;
		const task = lookup(selected.key);
		if (!task) return dialog.close();
		if (!task.local) {
			const message = task.event.source_type === "@tasks" ? "Удалить задачу?"
				: "Удалить событие со всеми его интервалами для всех участников календаря?";
			if (!task.event.can_delete || !confirm(message)) return;
			const id = task.event.event_id;
			removeButton.disabled = true;
			try {
				await deleteEvent(id);
			} catch (error) {
				const message = error.status === 403 ? "У вас нет права удалять это событие."
					: error.status === 404 ? "Событие больше недоступно." : describeError(error);
				if (selected?.key === task.key) {
					moveError.textContent = message;
					moveError.hidden = false;
				} else setStatus(message, true);
				return;
			} finally {
				removeButton.disabled = false;
			}
		}
		if (selected?.key === task.key) dialog.close();
		removeTask(task);
	});
	dialog.querySelector("#schedule-move-cancel").addEventListener("click", () => dialog.close());
	dialog.addEventListener("close", () => { selected = null; });

	function resetEditor() {
		dialog.close();
		clearSelection();
	}

	return { chooseTask, updateSelection, resetEditor };
};
