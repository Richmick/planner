window.scheduleRange = ({ grid, localStamp, localTime, addDays, minutesFromMidnight, timeLabel }) => {
	const toggle = document.getElementById("range-mode");
	const controls = document.getElementById("range-fields");
	const from = document.getElementById("range-from");
	const to = document.getElementById("range-to");
	let range = null;
	let origin = null;
	let enabled = false;

	function paint() {
		for (const track of grid.querySelectorAll(".schedule-day-track")) {
			track.querySelector(".range-fill")?.remove();
			if (!range) continue;
			const start = localTime(track.dataset.date, "00:00");
			const end = addDays(start, 1);
			if (range.end <= start || range.start >= end) continue;
			const top = range.start <= start ? 0 : minutesFromMidnight(range.start);
			const bottom = range.end >= end ? 1440 : minutesFromMidnight(range.end);
			const fill = document.createElement("div");
			fill.className = "range-fill";
			fill.style.top = top / 1440 * 100 + "%";
			fill.style.height = (bottom - top) / 1440 * 100 + "%";
			track.prepend(fill);
		}
	}

	function setRange(start, end) {
		range = { start, end };
		from.value = localStamp(start);
		to.value = localStamp(end);
		to.setCustomValidity("");
		paint();
	}

	function readFields() {
		const start = new Date(from.value);
		const end = new Date(to.value);
		const valid = start < end && localStamp(start) === from.value && localStamp(end) === to.value;
		to.setCustomValidity(valid ? "" : "Выберите конец после начала интервала.");
		range = valid ? { start, end } : null;
		paint();
	}

	function segment(event, byDay) {
		const node = document.elementFromPoint(event.clientX, event.clientY);
		const column = node?.closest("[data-date]");
		if (!column || !grid.contains(column)) return null;
		const date = column.dataset.date;
		if (byDay) {
			const start = localTime(date, "00:00");
			return { start, end: addDays(start, 1) };
		}
		if (!column.matches(".schedule-day-track")) return null;
		const rect = column.getBoundingClientRect();
		const hour = Math.floor(24 * (event.clientY - rect.top) / rect.height);
		const start = localTime(date, timeLabel(hour * 60));
		if (!start) return null;
		const end = new Date(start);
		end.setHours(hour + 1);
		return { start, end };
	}

	function setMode(active) {
		enabled = active;
		document.getElementById("range-hint").hidden = !active;
		toggle.setAttribute("aria-pressed", String(active));
		grid.classList.toggle("choose-range", active);
	}

	grid.addEventListener("pointerdown", (event) => {
		if (event.button !== 0 || !event.isPrimary) return;
		const byDay = Boolean(event.target.closest(".schedule-day-label"));
		if (!enabled && (byDay || event.target.closest("[data-task-key]") || event.pointerType === "touch")) return;
		const first = segment(event, byDay);
		if (!first) return;
		event.preventDefault();
		grid.setPointerCapture(event.pointerId);
		origin = { first, byDay, id: event.pointerId, previous: range };
		setRange(first.start, first.end);
	});
	grid.addEventListener("pointermove", (event) => {
		if (origin?.id !== event.pointerId) return;
		const current = segment(event, origin.byDay);
		if (!current) return;
		const first = origin.first;
		setRange(first.start < current.start ? first.start : current.start,
			first.end > current.end ? first.end : current.end);
	});
	grid.addEventListener("pointerup", (event) => {
		if (origin?.id !== event.pointerId) return;
		origin = null;
		controls.hidden = false;
		setMode(false);
	});
	grid.addEventListener("pointercancel", () => {
		if (!origin) return;
		range = origin.previous;
		origin = null;
		if (range) setRange(range.start, range.end);
		else paint();
	});
	toggle.addEventListener("click", () => setMode(!enabled));
	document.getElementById("range-clear").addEventListener("click", () => {
		range = null;
		controls.hidden = true;
		setMode(false);
		paint();
	});
	controls.addEventListener("submit", (event) => event.preventDefault());
	from.addEventListener("input", readFields);
	to.addEventListener("input", readFields);
	return { paint, value: () => range, active: () => enabled };
};
