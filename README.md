<div align="center">

<img src="brand/banner.webp" width="800" alt="BloodSocket">

**One message. 100,000 people. 0.35 seconds.**

Real time for your app, with Laravel or any other backend.

[Website](https://maraco91.github.io/BloodSocket/) · [Quick start](#quick-start) · [Laravel](laravel/README.md) · [Documentation](#documentation) · [Benchmarks](benchmarks/README.md) · [Contributing](CONTRIBUTING.md)

[![Tests](https://img.shields.io/github/actions/workflow/status/Maraco91/BloodSocket/tests.yml?branch=main&label=tests)](https://github.com/Maraco91/BloodSocket/actions/workflows/tests.yml)
[![Latest release](https://img.shields.io/github/v/release/Maraco91/BloodSocket?label=release&color=dc1f3a)](https://github.com/Maraco91/BloodSocket/releases/latest)
[![Version of Blood](https://img.shields.io/badge/dynamic/regex?url=https%3A%2F%2Fraw.githubusercontent.com%2FMaraco91%2FBloodSocket%2Fmain%2F.github%2Fworkflows%2Ftests.yml&search=blood-(%5B0-9.%5D%2B)-linux&replace=%241&label=Blood&color=dc1f3a)](https://github.com/anomalyco/blood)
[![MIT license](https://img.shields.io/github/license/Maraco91/BloodSocket?label=license&color=dc1f3a)](LICENSE)

<a href="trailer/README.md"><picture><source srcset="trailer/preview.avif" type="image/avif"><img src="trailer/poster.jpg" width="800" alt="The trailer: a drop of blood falls, five glasses fill with the memory that each server takes, and one message turns a crowd of 100,000 people red in 0.35 seconds."></picture></a>

</div>

> [!WARNING]
> **BloodSocket is experimental.** Its tests cover overload, crashes and the official client libraries, but it has no production use, no independent security review and no long sessions with real browsers behind it. Read [the limitations](#limitations) before you rely on it.

## What it is

A WebSocket server. Your app sends it one message, and everyone who is online gets it right away: a chat, a live score, an auction, an order that is ready.

<div align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="brand/flow-dark.svg"><img src="brand/flow-light.svg" width="800" alt="Your app sends one message to BloodSocket, which passes it on to everyone who is online."></picture></div>

- **Light.** 100,000 encrypted connections take 865 MiB of the machine's memory, with [kernel TLS](docs/deployment.md#kernel-tls).
- **Fast.** One message reaches all of them in 0.35 seconds.
- **Nothing else to run.** It is one server on one Linux machine, and it handles TLS itself. No Redis, no Node.js, no reverse proxy.
- **It speaks Pusher.** Laravel Echo, Pusher JS and Pusher's PHP library connect to it as they are, with another address and other keys. See [what it supports](docs/protocol.md).
- **All or nothing.** When it is too busy it refuses the whole message and delivers it to nobody, so you can send it again.

It is written in [Blood](https://github.com/anomalyco/blood), with C for OpenSSL and the kernel.

## Quick start

You need Docker 25 or newer with Compose, on 64-bit Linux (x86) or in WSL on Windows:

```bash
git clone https://github.com/Maraco91/bloodsocket.git
cd bloodsocket
bash up.sh
```

The server is now on `https://localhost:8443`, with a test certificate in `certs/` and a random secret in `.env`. If your app is not on `http://localhost:8000`, give its address the first time: `bash up.sh http://shop.test`.

**With Laravel**, `up.sh` has printed the lines to paste into your app. The [Laravel guide](laravel/README.md) does the rest in four steps, with an installer that never overwrites your files. Then you send an event as usual:

```php
event(new \App\Events\OrderReady(7, 271));
```

And the page hears it:

```js
echo.private('orders.7').listen('.OrderReady', e => console.log(e.order))
```

**Without Laravel**, [try it by hand](docs/protocol.md#try-it-by-hand) from two terminals.

To change a setting, edit `.env` and run `bash up.sh` again. To stop the server, run `docker compose down`.

## What it costs

With 100,000 people connected, BloodSocket takes 8.7 times less memory than Laravel Reverb:

<div align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="brand/memory-dark.svg"><img src="brand/memory-light.svg" width="800" alt="MiB of memory with 100,000 people connected: BloodSocket 865, µWebSockets.js 961, Sockudo 6,189, Socket.IO 6,988, Laravel Reverb 7,556."></picture></div>

This is the memory of the whole machine, and it needs [kernel TLS](docs/deployment.md#kernel-tls). Without it, BloodSocket takes 2,535 MiB.

<details>
<summary><b>All the numbers</b></summary>
<br>

One event to 100,000 clients on one channel, over TLS, on a server with 8 virtual CPUs. The clients are on another machine. BloodSocket runs one worker per CPU, 8 instead of the usual 4. Average of four runs on two servers:

| Server | Memory of the machine | Last client reached | CPU |
|---|---:|---:|---:|
| **BloodSocket 0.1.0, as in Docker** | 865 MiB | 353 ms | 2.7 s |
| **BloodSocket 0.1.0, fastest setup** | 867 MiB | 330 ms | 2.5 s |
| µWebSockets.js 20.72.0 | 961 MiB | 332 ms | 2.6 s |
| Sockudo 5.3.0 | 6,189 MiB | 504 ms | 3.5 s |
| Socket.IO 4.8.4 | 6,988 MiB | 620 ms | 4.9 s |
| Laravel Reverb 1.15.0 | 7,556 MiB | 623 ms | 5.0 s |

BloodSocket is as fast as µWebSockets.js, a library in C++, and speaks the Pusher protocol. Without kernel TLS the same test takes 384 ms and 2,535 MiB.

</details>

The [benchmark page](benchmarks/README.md) has the method, what these numbers do not say, the raw data and the programs to run it again.

## Documentation

| Page | What you find |
|---|---|
| [Laravel guide](laravel/README.md) | Connect an app, private, presence and encrypted channels |
| [Going online](docs/deployment.md) | Real certificate and its renewal, Docker, systemd, metrics, what happens when it fails |
| [Configuration](docs/configuration.md) | Every setting |
| [Protocol support](docs/protocol.md) | Supported features, limits, status codes |
| [How it works](docs/architecture.md) | The design, why some of it is C, the compact profile |
| [Benchmarks](benchmarks/README.md) | Results, method and raw data |
| [Changelog](CHANGELOG.md) | What changed in each version |
| [Brand](brand/README.md) | Logo, colours and words |

## Limitations

- **One machine.** There is no clustering. If you need several nodes, or [features that are missing here](docs/protocol.md), look at [Laravel Reverb](https://laravel.com/docs/12.x/reverb), which is maintained by the Laravel team, or [Sockudo](https://github.com/sockudo/sockudo), a Pusher-compatible server in Rust.
- **Linux on x86-64 only.**
- **Public channels must be listed** in `BS_PUBLIC`, by name or with a wildcard, such as `chat.*`.
- **No replay.** Events sent while a client is offline are lost to it. There is no delivery confirmation.
- **Restarts are visible.** Clients are disconnected and come back by themselves, and presence is rebuilt as they do. Events that were already accepted are delivered first, but a crash can lose them.
- **No limit on how fast an IP address connects.** `BS_PER_IP` limits how many connections it has, and `BS_PENDING` the memory that unfinished ones can take, but a flood of new connections can still slow down other clients. Filter it in a firewall or load balancer.
- **Signed requests can be replayed** within their 300-second window. Add an id to events that must not be processed twice.
- **Not tested:** real browsers over long sessions, a full login flow in Laravel, traffic from the internet, and the systemd unit with its complete sandbox on a real host.

## Contributing

Anyone can [open an issue](https://github.com/Maraco91/bloodsocket/issues/new/choose) or send a pull request. [CONTRIBUTING.md](CONTRIBUTING.md) says how to build, test and find your way in the code. For a security problem, see [SECURITY.md](SECURITY.md).

## License

[MIT](LICENSE). The WebSocket framing in `src/websocket.blood` derives from Blood, also under MIT: see [`LICENSE-Blood`](LICENSE-Blood). The compiled server also contains parts of Blood's standard library, with its [third-party notices](https://github.com/anomalyco/blood/blob/v0.0.30/THIRD-PARTY-NOTICES.md).

BloodSocket is an independent project. It is not affiliated with, or endorsed by, Blood, Laravel, Pusher or the projects it is compared with. Their names and logos belong to their owners.

<div align="center">
<br>
<img src="brand/mark.svg" width="28" alt="">

Made by MyHeroDev in Blood.

</div>
