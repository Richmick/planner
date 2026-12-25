(() => {
	let refreshing;
	let generation = 0;

	function saveSession(account, remember) {
		localStorage.setItem("user-id", account.id);
		if (remember && account.refresh) localStorage.setItem("refresh", account.refresh);
		else localStorage.removeItem("refresh");
		++generation;
	}

	function clearSession() {
		localStorage.removeItem("user-id");
		localStorage.removeItem("refresh");
		++generation;
		window.dispatchEvent(new Event("session-ended"));
	}

	async function send(url, options) {
		const attempt = () => fetch(url, {
			credentials: "same-origin", signal: AbortSignal.timeout(10_000), ...options
		});
		let response = await attempt();
		if (response.status === 429 && (options.method ?? "GET") === "GET") {
			const delay = response.headers.get("Retry-After");
			if (delay && /^[0-3]$/.test(delay)) {
				await new Promise((resolve) => setTimeout(resolve, Number(delay) * 1000));
				response = await attempt();
			}
		}
		return response.status === 419 ? attempt() : response;
	}

	async function renew(token) {
		const response = await send("/api/login", {
			method: "POST",
			headers: { "Content-Type": "application/json" },
			body: JSON.stringify({ refresh: token })
		});
		if (token !== localStorage.getItem("refresh")) return null;
		if (!response.ok) {
			if ([400, 401, 403].includes(response.status)) clearSession();
			return response;
		}
		const account = await response.json();
		if (token !== localStorage.getItem("refresh")) return null;
		const user = localStorage.getItem("user-id");
		if (!account?.id || (user && String(account.id) !== user)) {
			clearSession();
			return null;
		}
		saveSession(account, true);
		window.dispatchEvent(new Event("session-restored"));
		return response;
	}

	async function request(url, options = {}) {
		const endpoint = new URL(url, location.href);
		const session = generation;
		const user = localStorage.getItem("user-id");
		const response = await send(url, options);
		if (response.status !== 401 || endpoint.origin !== location.origin ||
			!endpoint.pathname.startsWith("/api/") || ["/api/login", "/api/logout", "/api/auth/logup"].includes(endpoint.pathname)) {
			return response;
		}
		if (user && user !== localStorage.getItem("user-id")) return response;
		if (session === generation) {
			const token = localStorage.getItem("refresh");
			if (!token) {
				if (user) clearSession();
				return response;
			}
			refreshing ??= renew(token).finally(() => { refreshing = null; });
			const result = await refreshing;
			if (!result?.ok) return result?.status === 429 || result?.status >= 500 ? result : response;
		}
		if (!localStorage.getItem("user-id") || (user && user !== localStorage.getItem("user-id"))) return response;
		return send(url, options);
	}

	window.plannerApi = { request, saveSession, clearSession };
})();
