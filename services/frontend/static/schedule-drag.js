window.scheduleDrag = ({ grid, pool, taskFrom, locked, fits, localTime, timeLabel, moveTask, highlight, finish }) => {
	let task = null;
	let offset = 0;
	let target = null;
	const preview = document.createElement("div");
	preview.className = "drop-preview";

	function clear() {
		target?.classList.remove("is-drop-target", "is-blocked");
		preview.remove();
		target = null;
	}

	function position(event, track) {
		const rect = track.getBoundingClientRect();
		const top = event.clientY - rect.top - offset;
		const minutes = Math.round(top / rect.height * 96) * 15;
		if (minutes < 0 || minutes >= 1440) return null;
		const start = localTime(track.dataset.date, timeLabel(minutes));
		if (!start || !fits(task, start)) return null;
		preview.style.top = minutes / 1440 * 100 + "%";
		preview.textContent = timeLabel(minutes);
		return start;
	}

	function endDrag() {
		if (!task) return;
		task = null;
		clear();
		finish();
	}

	function enable(node, findTarget) {
		node.addEventListener("dragstart", (event) => {
			const candidate = taskFrom(event.target);
			if (!candidate || locked(candidate)) {
				event.preventDefault();
				return;
			}
			task = candidate;
			const card = event.target.closest("[data-task-key]");
			offset = event.clientY - card.getBoundingClientRect().top;
			event.dataTransfer.effectAllowed = "move";
			event.dataTransfer.setData("text/plain", task.key);
			highlight(task);
		});
		node.addEventListener("dragover", (event) => {
			if (!task) return;
			const next = findTarget(event.target);
			if (next !== target) clear();
			target = next;
			if (!target) return;
			event.preventDefault();
			const valid = target === pool || Boolean(position(event, target));
			target.classList.toggle("is-drop-target", valid);
			target.classList.toggle("is-blocked", !valid);
			event.dataTransfer.dropEffect = valid ? "move" : "none";
			if (!valid || target === pool) preview.remove();
			else if (!preview.isConnected) target.append(preview);
		});
		node.addEventListener("dragleave", (event) => {
			if (target && !target.contains(event.relatedTarget)) clear();
		});
		node.addEventListener("drop", (event) => {
			if (!task) return;
			event.preventDefault();
			const track = findTarget(event.target);
			const start = track && track !== pool ? position(event, track) : null;
			const current = task;
			endDrag();
			if (track === pool || start) moveTask(current, start);
		});
	}

	enable(grid, (node) => node.closest(".schedule-day-track"));
	enable(pool, () => pool);
	document.addEventListener("dragend", endDrag);
	return { active: () => Boolean(task) };
};
