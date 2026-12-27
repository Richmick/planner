(() => {
	const toggle = document.getElementById("push-toggle");
	const status = document.getElementById("push-status");
	const user = localStorage.getItem("user-id");
	const key = "planner-push-" + user;
	const cdn = "https://www.gstatic.com/firebasejs/13.5.1/";
	let config;
	let firebase;
	let active = Boolean(localStorage.getItem(key));
	let subscribing = false;

	function feedback(message) {
		if (!status) return;
		status.textContent = message;
		status.hidden = !message;
	}

	function render() {
		if (!toggle) return;
		toggle.textContent = active ? "Отключить push-уведомления" : "Включить push-уведомления";
		toggle.setAttribute("aria-pressed", String(active));
		toggle.disabled = false;
	}

	async function device(method, fid) {
		if (user !== localStorage.getItem("user-id")) throw new Error("Session changed");
		const response = await plannerApi.request("/api/notifier/devices", {
			method,
			headers: { "Content-Type": "application/json" },
			body: JSON.stringify({ fid }),
			signal: AbortSignal.timeout(5000)
		});
		if (!response.ok) throw new Error("Device registration failed");
	}

	async function detach() {
		subscribing = false;
		const fid = localStorage.getItem(key);
		if (!fid) return;
		await device("DELETE", fid);
		active = false;
		localStorage.removeItem(key);
	}

	window.plannerPush = { detach };
	if (!user || (!toggle && !active) || !window.isSecureContext ||
		!("Notification" in window) || !("serviceWorker" in navigator)) return;

	async function save(fid) {
		if (!subscribing && !localStorage.getItem(key)) return;
		const previous = localStorage.getItem(key);
		if (previous && previous !== fid) await device("DELETE", previous);
		await device("PUT", fid);
		localStorage.setItem(key, fid);
		active = true;
	}

	function received() {
		if (!localStorage.getItem(key) || user !== localStorage.getItem("user-id")) return;
		if (toggle) window.dispatchEvent(new Event("planner-push"));
		else {
			const link = document.createElement("a");
			link.href = "/calendar#notification-tools";
			link.textContent = "Новое уведомление в расписании";
			const notice = document.getElementById("site-feedback");
			notice.replaceChildren(link);
			notice.hidden = false;
		}
	}

	async function initialize() {
		const [{ initializeApp }, sdk] = await Promise.all([
			import(cdn + "firebase-app.js"), import(cdn + "firebase-messaging.js")
		]);
		if (!await sdk.isSupported()) throw new Error("Unsupported browser");
		const { vapidKey, ...options } = config;
		const messaging = sdk.getMessaging(initializeApp(options));
		const worker = await navigator.serviceWorker.register(
			"/firebase-messaging-sw.js?" + new URLSearchParams(options),
			{ scope: "/firebase-cloud-messaging-push-scope" }
		);
		sdk.onMessage(messaging, received);
		let registration;
		sdk.onRegistered(messaging, (fid) => {
			registration = save(fid);
			registration.catch(() => feedback("Не удалось привязать браузер к аккаунту."));
		});
		return {
			async subscribe() {
				await sdk.register(messaging, { vapidKey, serviceWorkerRegistration: worker });
				await registration;
			},
			unsubscribe: () => sdk.unregister(messaging)
		};
	}

	async function subscribe() {
		subscribing = true;
		try {
			firebase ??= await initialize();
			if (subscribing) await firebase.subscribe();
		} finally {
			subscribing = false;
		}
	}

	async function change() {
		toggle.disabled = true;
		feedback("");
		try {
			if (active) {
				await detach();
				await firebase?.unsubscribe();
			} else {
				if (await Notification.requestPermission() !== "granted") {
					feedback("Разрешите уведомления в настройках браузера.");
					return;
				}
				await subscribe();
			}
		} catch {
			feedback("Не удалось изменить настройки уведомлений. Попробуйте ещё раз.");
		} finally {
			render();
		}
	}

	async function start() {
		const response = await plannerApi.request("/api/notifier/config");
		if (!response.ok) return;
		config = await response.json();
		if (!config.projectId || !config.appId || !config.apiKey || !config.vapidKey || !config.messagingSenderId) return;
		if (toggle) {
			toggle.hidden = false;
			toggle.disabled = true;
			toggle.addEventListener("click", change);
		}
		if (active) {
			if (Notification.permission === "granted") await subscribe();
			else await detach();
		}
	}

	start().catch(() => feedback("Не удалось подключить push-уведомления.")).finally(render);
})();
