# How it works

```
 Laravel ── signed POST ──► worker 1 ◄──┐
                                        │
 browsers ◄───── WSS ─────► worker 2 ◄──┼──► ring in shared memory
                                        │
 browsers ◄───── WSS ─────► worker N ◄──┘
                               ▲
                launcher: starts the workers, watches their progress
```

1. **Workers.** `launcher` starts N copies of `bloodsocket`. They all listen on the same port with `SO_REUSEPORT`, so the kernel spreads connections among them. Each worker is a single thread around epoll.
2. **Publishing.** Any worker can receive a publication. It checks the signature from the headers alone, before it collects the body, then writes the event once to a ring in shared memory and wakes the others through eventfd. No broker is involved.
3. **The ring.** It has 128 slots of 8 KiB. A message takes as many consecutive slots as it needs and becomes visible in one step, together with the rest of its batch. If the slowest worker has not freed enough room, the publisher gets a 503.
4. **Delivery.** Every worker reads the same messages in the same order, builds each WebSocket frame once and sends it to its own subscribers. A client that floods the server gets one read per turn, so it cannot starve the others.
5. **Presence.** Joins and leaves travel through the ring too, so all workers apply them in the same order and hold the same member list.

## The files

| In `src/` | Contents |
|---|---|
| `main.blood` | Event loop, HTTP, WebSocket upgrade, timeouts |
| `protocol.blood` | Pusher messages, signatures, publishing |
| `pubsub.blood` | Subscriptions and delivery |
| `presence.blood` | Presence channels |
| `websocket.blood` | WebSocket handshake and framing, derived from Blood's own library |
| `metrics.blood` | The page for Prometheus |
| `native.blood` | The list of C functions that Blood calls |

| In `src/native/` | Contents |
|---|---|
| `tls.c` | OpenSSL, kernel TLS, signatures |
| `io_uring.c` | Sends one frame to many sockets |
| `shared_ring.c` | The ring in shared memory |
| `launcher.c` | Starts the workers and watches them |
| `shared_memory.h` | Layout of the memory that workers and launcher share |
| `addresses.c` | The limit of connections per IP address |
| `metrics.c` | The numbers of all the workers, in shared memory |
| `internal.h` | What these files share |

## Why some of it is C

The logic of the server is in Blood: event loop, HTTP, WebSocket, Pusher protocol, channels and presence. That is more than half of the code. The C files deal with OpenSSL and the kernel, and each one is there for a reason that holds for Blood 0.0.30:

- **`tls.c`.** Blood has its own TLS and cryptography, but its guide calls them early, unaudited and not for production. OpenSSL is also what hands connections over to kernel TLS.
- **`io_uring.c`.** In Blood's io_uring library every send owns its buffer. This server sends one frame to thousands of sockets from the same memory, through registered descriptors.
- **`shared_ring.c`.** Several processes write to the ring, so they need a lock in shared memory. Blood can load and store there, but has no atomic exchange to build that lock.
- **`metrics.c`.** The numbers of a worker are read by the others, in shared memory too.
- **`addresses.c`.** All the workers add to the same counters at the same time, so it needs atomic additions in shared memory.
- **`launcher.c`.** It needs `fork`, `prctl` and `memfd_create`, which Blood's standard library does not expose.

Blood can call the same system functions directly, but working on raw memory takes its `Unsafe` interface, without the checks that make the language worth using. The cost of C is the same: the Blood compiler does not check memory use in these files. That is why they stay small, and why `npm run test:native` tests the ring and the io_uring sends on their own.

## The compact profile

With TLS in OpenSSL 3.5, each connection costs this server about 26 KiB, and 9 with the compact profile. Linux can encrypt and decrypt TLS records itself (kTLS). Once both directions are in the kernel and the WebSocket upgrade is done, the server frees the OpenSSL object and keeps only the socket.

This needs TLS 1.3, the `tls` module of a [kernel that is up to date](deployment.md#kernel-tls) and an OpenSSL that enables kTLS for receiving. Debian 13's OpenSSL 3.5 does, which is why the image is based on it. OpenSSL 3.0.13 in Ubuntu 24.04 only does it for sending, so `BS_COMPACT=1` has no effect there. Connections that do not qualify stay in OpenSSL and keep working.

It has a price. Without OpenSSL nobody can answer TLS control messages, so a client that sends a TLS `KeyUpdate` is disconnected and has to reconnect. For the same reason the server cannot change keys on a connection: after 8 to 16 million records it closes it with code 4200, which tells Pusher JS to reconnect at once. Set `BS_COMPACT=0` if you prefer ordinary TLS handling and can spare the memory.
