# Protocol support

What BloodSocket supports of the Pusher protocol, its limits and its answers. For an app in Laravel, start from the [Laravel guide](../laravel/README.md).

## Features

| Feature | Supported | Notes |
|---|---|---|
| Public channels | Yes | Only those listed in `BS_PUBLIC`, by name or with a wildcard such as `chat.*` |
| Private channels | Yes | Standard Pusher signatures |
| Presence channels | Yes | Up to 100 users and 512 sockets per channel |
| Client events (whispers) | Yes | Private and presence channels, 10 per second per socket |
| Excluding the sender (`toOthers()`) | Yes | Through `socket_id` |
| `POST /apps/{id}/events` | Yes | Up to 100 channels per event |
| `POST /apps/{id}/batch_events` | Yes | Up to 10 events, one channel each |
| Encrypted channels (`private-encrypted-*`) | Yes | The key stays in your app, and the server cannot read the data. No whispers. The limit on event data applies after encryption, which makes the data about a third larger. See [the Laravel guide](../laravel/README.md#encrypted-channels) |
| Cache channels, user authentication, webhooks | No | |
| Channel and user queries over HTTP | No | |
| HTTP fallback transports, compression | No | WebSocket over TLS only |
| More than one app per server | No | Run one group per app |
| More than one host | No | A second server does not see the first one's events |

**Publishing is all or nothing.** An event sent to several channels, or a batch, is accepted whole or refused whole. A 503 means that nothing was delivered and the request can be repeated.

## Limits

| Limit | Value |
|---|---|
| Event data | 10,240 bytes, before JSON escaping |
| Event name | 200 bytes, no control characters, not starting with `pusher:` or `pusher_internal:` |
| Channel name | 164 characters from `A-Z a-z 0-9 _ - = @ , . ;` |
| Channels per connection | 64 |
| Presence `channel_data` | 1,024 bytes |
| Request body | 160 KiB, `Content-Length` required |
| Incoming WebSocket message | 16 KiB, in a single frame |
| Timestamp of a signed request | Within 300 seconds of the server clock |
| Data queued for a slow client | 128 KiB, then it is disconnected |
| Silence from a client | After 45 to 60 seconds the server sends a WebSocket ping, which browsers and client libraries answer by themselves. After 90 it disconnects the client. See [`BS_SILENCE`](configuration.md) |

## Answers to a publish request

| Status | Meaning |
|---|---|
| 200 | Accepted: it goes to everyone who is subscribed now. It does not say that each client has received it |
| 400 | The body is not valid JSON or lacks a required field |
| 401 | Wrong key, signature, timestamp or body checksum |
| 404 | Unknown path or app id |
| 413 | Event data over the limit |
| 422 | Invalid event name, channel name or number of channels or events |
| 503 | Too busy; nothing was published |

Each HTTPS connection serves one request, over TLS 1.2 or newer. A WebSocket upgrade from an `Origin` that is not in `BS_ORIGINS` gets a 403, and the log names it, at most once a minute for each worker. Upgrades with an unknown app key are closed without a response, and so is anything that breaks the HTTP rules or the limits on the body.

## Try it by hand

With the server started by `bash up.sh`, open a client in a second terminal, from the project folder, and subscribe to the `news` channel:

```bash
npx wscat --ca certs/fullchain.pem -c wss://localhost:8443/app/app-key
> {"event":"pusher:subscribe","data":{"channel":"news"}}
```

Then publish an event from the first one. Any Pusher server library does this signing for you:

```bash
secret=$(sed -n 's/^BS_APP_SECRET=//p' .env)
body='{"name":"Alert","channel":"news","data":"{\"seq\":1}"}'
query="auth_key=app-key&auth_timestamp=$(date +%s)&auth_version=1.0&body_md5=$(printf %s "$body" | md5sum | cut -d' ' -f1)"
signature=$(printf 'POST\n/apps/app/events\n%s' "$query" | openssl dgst -sha256 -hmac "$secret" -r | cut -d' ' -f1)
curl --cacert certs/fullchain.pem -d "$body" \
  "https://localhost:8443/apps/app/events?$query&auth_signature=$signature"
```

The subscriber receives `{"event":"Alert","channel":"news","data":"{\"seq\":1}"}`.
