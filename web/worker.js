/* SPDX-License-Identifier: AGPL-3.0-only */
// The headers a static origin cannot set. Assets are fetched as they are, so
// a deployment does not leave an old client in a cache of its own.
self.addEventListener('install', event => event.waitUntil(self.skipWaiting()));
self.addEventListener('activate', event => event.waitUntil(self.clients.claim()));
self.addEventListener('fetch', event => {
  const request = event.request;
  if (new URL(request.url).origin !== self.location.origin) return;
  // Asked of the cache alone and not as the page's own (devtools, some of
  // Firefox's): fetching it again throws, and the page got a network error.
  if (request.cache === 'only-if-cached' && request.mode !== 'same-origin') return;
  event.respondWith((async () => {
    let response;
    try { response = await fetch(request); } catch { return Response.error(); }
    if (response.status === 0) return response;
    const headers = new Headers(response.headers);
    headers.set('Cross-Origin-Opener-Policy', 'same-origin');
    headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
    headers.set('Cross-Origin-Resource-Policy', 'same-origin');
    return new Response(response.body, { status: response.status, statusText: response.statusText, headers });
  })());
});

// FOSS-first standard Web Push / UnifiedPush Matrix Push Gateway handler (zero Firebase/FCM SDK).
self.addEventListener('push', event => {
  event.waitUntil((async () => {
    let payload = {};
    try {
      if (event.data) payload = event.data.json();
    } catch {
      payload = { notification: { room_name: 'Progressive Chat', content: { body: event.data ? event.data.text() : '' } } };
    }
    const notif = payload.notification || payload;
    const title = notif.room_name || 'Progressive Chat';
    const body = (notif.content && notif.content.body) ? notif.content.body : 'New encrypted message';
    await self.registration.showNotification(title, {
      body,
      tag: notif.room_id || 'progressive-chat-unifiedpush',
      data: { room_id: notif.room_id || '', event_id: notif.event_id || '' },
    });
  })());
});

self.addEventListener('notificationclick', event => {
  event.notification.close();
  event.waitUntil((async () => {
    const clients = await self.clients.matchAll({ type: 'window', includeUncontrolled: true });
    if (clients.length > 0) {
      await clients[0].focus();
      clients[0].postMessage({ type: 'unifiedpush_open', data: event.notification.data || {} });
      return;
    }
    await self.clients.openWindow('./');
  })());
});
