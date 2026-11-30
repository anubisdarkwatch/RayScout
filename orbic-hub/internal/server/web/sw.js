const APP_CACHE = 'rayscout-app-v050';
const TILE_CACHE = 'rayscout-tiles-v1';

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches.open(APP_CACHE).then((cache) => cache.addAll(['/', '/logo.jpg', '/manifest.json'])).catch(() => {})
  );
  self.skipWaiting();
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches.keys().then((keys) => Promise.all(
      keys.filter((k) => k !== APP_CACHE && k !== TILE_CACHE).map((k) => caches.delete(k))
    ))
  );
  self.clients.claim();
});

self.addEventListener('fetch', (event) => {
  const url = event.request.url;
  // Cache-first for Esri Street Map tiles so field drives work 100% offline!
  if (url.includes('arcgisonline.com') && url.includes('/tile/')) {
    event.respondWith(
      caches.open(TILE_CACHE).then(async (cache) => {
        const hit = await cache.match(event.request);
        if (hit) return hit;
        try {
          const resp = await fetch(event.request, { mode: 'cors' });
          if (resp && resp.ok) cache.put(event.request, resp.clone());
          return resp;
        } catch (err) {
          return new Response('', { status: 504 });
        }
      })
    );
    return;
  }
  // Network-first for live APIs, cache fallback for shell assets.
  if (url.includes('/api/')) return;
  event.respondWith(
    fetch(event.request).catch(() => caches.match(event.request))
  );
});
