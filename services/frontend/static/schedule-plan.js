// Place the tightest deadlines first. All intervals are half-open.
window.planTasks = (tasks, range, { effectiveInterval, bounds, duration, locked }, redistribute) => {
	const occupied = [];
	const candidates = [];
	for (const task of tasks) {
		const interval = effectiveInterval(task);
		const inRange = interval && interval.start >= range.start && interval.end <= range.end;
		if (!locked(task) && (redistribute ? inRange : !interval)) {
			const length = duration(task);
			const { min, max } = bounds(task);
			candidates.push({ task, min, max: Math.min(max, range.end - length), length });
		} else if (interval && interval.start < range.end && interval.end > range.start) {
			occupied.push(interval);
		}
	}
	candidates.sort((a, b) => a.max - b.max || b.min - a.min || b.length - a.length);
	occupied.sort((a, b) => a.start - b.start);
	const placements = new Map();
	const skipped = [];
	for (const { task, min, max, length } of candidates) {
		let start = Math.max(range.start, min);
		let index = 0;
		while (index < occupied.length && start + length > occupied[index].start) {
			start = Math.max(start, occupied[index].end);
			++index;
		}
		if (start > max) {
			skipped.push(task);
			continue;
		}
		occupied.splice(index, 0, { start, end: start + length });
		placements.set(task.key, new Date(start).toISOString());
	}
	return { placements, skipped };
};
