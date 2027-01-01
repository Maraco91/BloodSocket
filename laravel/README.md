# Laravel, Echo and Pusher JS

BloodSocket plugs into Laravel's own `pusher` broadcasting driver: only the host and the credentials change. Laravel publishes over HTTPS with `pusher/pusher-php-server` and decides who may join each channel. Browsers receive events over WSS with Laravel Echo and Pusher JS. The signing secret never reaches the browser.

Tested with Laravel 12.78, Pusher PHP 7.3, Laravel Echo 2.6.5 and Pusher JS 8.6.0. Laravel 13 has not been tested yet.

## 1. Add the files to your app

Run this from the root of the Laravel app. The first `install.php` call only prints what it would create; `--apply` creates it. Existing files are never overwritten: compare them with the ones in `stubs/` and merge by hand.

```bash
export BS_DIR=/path/to/bloodsocket
composer require pusher/pusher-php-server:^7.3
npm install laravel-echo@2.6.5 pusher-js@8.6.0
php "$BS_DIR/laravel/install.php" "$PWD"
php "$BS_DIR/laravel/install.php" "$PWD" --apply
```

Every file is under [`stubs/`](stubs), at the path it takes in your app:

| File | Purpose |
|---|---|
| `config/bloodsocket.php` | The broadcasting connection |
| `config/broadcasting.php` | Only for apps that do not have this file |
| `routes/channels.php` | Example authorization rules |
| `app/Events/OrderReady.php` | Example event |
| `resources/js/bloodsocket/` | Echo configured for BloodSocket |

Then check three things:

- **Connection.** If `config/broadcasting.php` already exists, add `'bloodsocket' => require __DIR__.'/bloodsocket.php',` to its `connections`, and make sure the default reads `BROADCAST_CONNECTION`.
- **Routes.** The broadcasting routes must be registered exactly once. In a standard Laravel 12 app, add `channels: __DIR__.'/../routes/channels.php',` to `withRouting(...)` in `bootstrap/app.php`. If you already call `withBroadcasting`, keep that instead.
- **Authorization.** The example lets users listen only to their own orders. Rooms need a `join-room` gate that you define from your own membership data; until you do, nobody can join. Members of a room see each other's `id` and `name`, so choose deliberately what you return.

`OrderReady` is broadcast synchronously. For queued events use `ShouldBroadcast` and run a queue worker.

## 2. Point Laravel at the server

In the app's `.env`:

```dotenv
BROADCAST_CONNECTION=bloodsocket
BLOOD_APP_ID=shop
BLOOD_APP_KEY=shop-public
BLOOD_APP_SECRET=<same value as BS_APP_SECRET>
BLOOD_HOST=socket.example.org
BLOOD_PORT=8443
VITE_BLOOD_APP_KEY=shop-public
VITE_BLOOD_HOST=socket.example.org
VITE_BLOOD_PORT=8443
```

`BLOOD_APP_ID`, `BLOOD_APP_KEY` and `BLOOD_APP_SECRET` must match `BS_APP_ID`, `BS_APP_KEY` and `BS_APP_SECRET` on the server. `BLOOD_HOST` must match the certificate, and both PHP and the browser must trust its issuer. For the test certificate, also set `BLOOD_CA` to the full path of `certs/fullchain.pem`. `bash up.sh` prints all these lines ready to paste.

On the server, add the origin of your pages to `BS_ORIGINS`, for example `https://shop.example.org`. Public channels are refused unless they are listed in `BS_PUBLIC`; the example below uses `BS_PUBLIC=news`. If you put a proxy in front, it must keep the path, the signed query string and the WebSocket `Upgrade` headers.

## 3. Connect the browser

Add the CSRF token to the page layout:

```html
<meta name="csrf-token" content="{{ csrf_token() }}">
```

Import Echo once in your Vite entry point, after Axios if you use it, and remove any other Echo instance from your bootstrap file. This example assumes that user 7 is logged in and may join room 7:

```js
import echo from './bloodsocket/echo.mjs'
window.Echo = echo

echo.channel('news').listen('.Alert', console.log)
echo.private('orders.7').listen('.OrderReady', e => console.log(e.order))

const room = echo.join('room.7')
  .here(console.log).joining(console.log).leaving(console.log)
  .listenForWhisper('typing', console.log)

// Once subscribed:  room.whisper('typing', { active: true })
// When leaving the page:  echo.leave('room.7')
```

Rebuild and check that the authorization route exists:

```bash
php artisan config:clear
php artisan route:list --path=broadcasting
npm run build
```

## 4. Send an event

With the page open, run this in `php artisan tinker`:

```php
event(new \App\Events\OrderReady(7, 271));
```

From a controller, `broadcast(new \App\Events\OrderReady(7, 271))->toOthers();` skips the socket that made the request. Other tabs of the same user still receive it. Echo adds the `X-Socket-ID` header to Axios requests; with `fetch`, set it yourself from `echo.socketId()`.

## Encrypted channels

They are optional. Laravel encrypts the data of the event and the browser decrypts it, so not even the server of BloodSocket can read it. Names of channels and events stay readable.

1. Make a key with `openssl rand -base64 32` and put it in the `.env` of the app, as `BLOOD_ENCRYPTION_KEY`. An app that was installed before 0.2.0 also needs the `encryption_master_key_base64` line of [`config/bloodsocket.php`](stubs/config/bloodsocket.php).
2. In `resources/js/bloodsocket/client.mjs`, import Pusher from `pusher-js/with-encryption` instead of `pusher-js`.
3. In the event, return `new EncryptedPrivateChannel('orders.7')` from `broadcastOn()`. In the page, use `echo.encryptedPrivate('orders.7')`. The rule in `routes/channels.php` is the same as for the private channel `orders.7`.

## Behaviour to know about

- **Full rooms.** A presence channel holds up to 100 users and 512 sockets. Whoever finds it full gets `pusher:subscription_error` with type `LimitReached`, which Echo passes to `.error()`. The connection and its other channels stay up. Pusher JS retries that subscription only after a reconnection.
- **Presence.** Several tabs of one user count as one member. `user_id` must be a string of up to 128 characters or a non-negative integer, `user_info` must be an object, and `channel_data` may take up to 1,024 bytes. Presence lives in memory and is rebuilt from scratch after a restart, as clients reconnect.
- **Whispers.** They come from other clients, so never use them for anything that needs trust. Limits: private and presence channels only, 10 per second per socket, 10,240 bytes of data.
- **Publishing.** If the server answers 503 it has delivered nothing, so the job can be retried.
- **Missed events.** Nothing is replayed after a reconnection. Reload the state you need from your API.

The full list of limits and missing Pusher features is in [protocol support](../docs/protocol.md).

## What has been tested

`npm run test:laravel` runs a real Laravel app with these templates: channel authorization, presence, whispers, `toOthers()`, multi-channel events, batches and encrypted channels. It uses test identities and runs Echo in Node.js. A real login session, a Vite build and a browser are not covered, so check those in your own app.

Reference: [Laravel broadcasting](https://laravel.com/docs/12.x/broadcasting), [Pusher protocol](https://pusher.com/docs/channels/library_auth_reference/pusher-websockets-protocol/), [Pusher HTTP API](https://pusher.com/docs/channels/library_auth_reference/rest-api/).
