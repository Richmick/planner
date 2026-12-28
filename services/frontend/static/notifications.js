window.initNotifications = ({ calendarsUrl, request, getJson, describeError, setFeedback, createText }) => {
	const inbox = document.getElementById("inbox");
	const notifications = document.getElementById("notification-tools");
	const inboxStatus = document.getElementById("inbox-status");
	const counter = document.getElementById("inbox-count");
	const dateFormat = new Intl.DateTimeFormat("ru-RU", { dateStyle: "short", timeStyle: "short" });
	let owner;
	let pending = false;
	let reload = false;
	let timer;

	async function grant(button, grantStatus, { calendar_id: calendarId, user_id: userId, access }) {
		button.disabled = true;
		setFeedback(grantStatus, "Предоставление доступа…");
		try {
			await request(`${calendarsUrl}/${calendarId}/access`, {
				method: "POST",
				body: { user_id: Number(userId), access }
			});
			setFeedback(grantStatus, "Доступ предоставлен.");
			button.hidden = true;
		} catch (error) {
			const message = error.status === 403 ? "У вас нет права выдавать доступ (403)." : describeError(error);
			setFeedback(grantStatus, `Не удалось предоставить доступ. ${message}`, true);
			button.disabled = false;
		}
	}

	function notificationItem(item) {
		const entry = document.createElement("li");
		entry.dataset.id = item.id;
		const date = new Date(item.created_at);
		if (!Number.isNaN(date.getTime())) {
			const time = createText("time", dateFormat.format(date));
			time.dateTime = item.created_at;
			entry.append(time);
		}
		if (item.event === "access-request") {
			const levels = { r: "чтение", w: "редактирование", s: "управление" };
			entry.append(createText("h3", `Запрос на ${levels[item.access]}`));
			entry.append(createText("p", `Пользователь №${item.user_id} запрашивает доступ к календарю №${item.calendar_id}.`));
			const button = createText("button", "Предоставить доступ");
			button.type = "button";
			const status = createText("p", "", "calendar-feedback");
			status.setAttribute("role", "status");
			button.addEventListener("click", () => grant(button, status, item));
			entry.append(button, status);
		} else {
			const changes = { insert: "Добавлено занятие", update: "Занятие изменено", delete: "Занятие удалено" };
			entry.append(createText("h3", changes[item.change] || "Изменение расписания"));
			const link = createText("a", `Открыть календарь №${item.calendar_id}`);
			link.href = "/calendar?calendar_id=" + encodeURIComponent(item.calendar_id);
			entry.append(link);
		}
		return entry;
	}

	function updateCounter() {
		const key = "notifications-seen-" + owner;
		const latest = Number(inbox.firstElementChild?.dataset.id);
		const seen = Number(localStorage.getItem(key)) || 0;
		if (notifications.open && !document.hidden && latest > seen) {
			localStorage.setItem(key, latest);
		}
		const unread = notifications.open ? 0 :
			Array.from(inbox.children).filter(entry => Number(entry.dataset.id) > seen).length;
		counter.textContent = String(unread);
		counter.setAttribute("aria-label", `Новых уведомлений: ${unread}`);
		counter.hidden = !unread;
	}

	function render(items) {
		const existing = new Map(Array.from(inbox.children, node => [node.dataset.id, node]));
		for (const [index, item] of items.entries()) {
			const id = String(item.id);
			const entry = existing.get(id) || notificationItem(item);
			existing.delete(id);
			if (inbox.children[index] !== entry) inbox.insertBefore(entry, inbox.children[index] || null);
		}
		for (const node of existing.values()) node.remove();
		setFeedback(inboxStatus, items.length ? "" : "Уведомлений пока нет.");
		updateCounter();
	}

	async function refresh() {
		clearTimeout(timer);
		const user = localStorage.getItem("user-id");
		if (owner !== user) {
			owner = user;
			inbox.replaceChildren();
			counter.hidden = true;
			setFeedback(inboxStatus, user ? "Загрузка…" : "Войдите в аккаунт, чтобы увидеть уведомления.");
		}
		if (!user || document.hidden) return;
		if (pending) {
			reload = true;
			return;
		}

		pending = true;
		let delay = 15000;
		try {
			const items = await getJson("/api/notifier/events");
			if (user === localStorage.getItem("user-id")) render(items);
		} catch (error) {
			if (user === localStorage.getItem("user-id")) setFeedback(inboxStatus, describeError(error), true);
			delay = 60000;
		} finally {
			pending = false;
			if (reload) {
				reload = false;
				refresh();
			} else if (!document.hidden && owner) {
				timer = setTimeout(refresh, delay);
			}
		}
	}

	notifications.addEventListener("toggle", () => {
		if (notifications.open) {
			updateCounter();
			refresh();
		}
	});
	window.addEventListener("planner-push", () => {
		if (notifications.open) refresh();
		else notifications.open = true;
	});
	window.addEventListener("storage", (event) => {
		if (!event.key || event.key === "user-id") refresh();
		else if (event.key === "notifications-seen-" + owner) updateCounter();
	});
	window.addEventListener("session-ended", refresh);
	window.addEventListener("session-restored", refresh);
	document.addEventListener("visibilitychange", refresh);
	if (location.hash === "#notification-tools") notifications.open = true;
	else refresh();
};
