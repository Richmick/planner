self.addEventListener("notificationclick", (event) => {
	event.stopImmediatePropagation();
	event.notification.close();
	event.waitUntil(self.clients.openWindow("/calendar#notification-tools"));
});

importScripts(
	"https://www.gstatic.com/firebasejs/13.5.1/firebase-app-compat.js",
	"https://www.gstatic.com/firebasejs/13.5.1/firebase-messaging-compat.js"
);

const params = new URL(self.location.href).searchParams;
firebase.initializeApp({
	projectId: params.get("projectId"),
	appId: params.get("appId"),
	apiKey: params.get("apiKey"),
	messagingSenderId: params.get("messagingSenderId")
});
firebase.messaging();
