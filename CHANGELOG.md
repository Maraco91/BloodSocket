# Changelog

## 0.2.0, 2027-01-01

- **Certificate renewal without a restart**: put the new files in place of the old ones. New connections get the new certificate and nobody is disconnected. With systemd, install the new unit and give the files the permissions in [Going online](docs/deployment.md#with-systemd).
- **A page that is missing from `BS_ORIGINS` is easy to find**: it gets a 403 instead of a closed connection, and the log says which address was refused.
- **Lost clients leave presence channels sooner**: after 90 seconds of silence instead of 300. The new setting `BS_SILENCE` changes it.
- **Wildcards in `BS_PUBLIC`**: `chat.*` allows every public channel that begins with `chat.`.
- **Encrypted channels**: `private-encrypted-*` channels work, with Echo's `encryptedPrivate()`. The server cannot read their data. See the [Laravel guide](laravel/README.md#encrypted-channels).
- **A limit of connections per IP address**: `BS_PER_IP`, off by default.
- **Metrics for Prometheus**: `GET /metrics`, off until `BS_METRICS_TOKEN` is set. See [Metrics](docs/deployment.md#metrics).
- **Docker image ready to use**: `up.sh` downloads `ghcr.io/maraco91/bloodsocket` instead of building it.
- **A stop or a restart loses no accepted event**: the server delivers them before it closes its clients, and spreads the closing over a second. After a frozen worker the service is back about 2 seconds sooner.

## 0.1.1, 2027-01-01

- **Clients that only listen stay connected**: Pusher JS sends no pings while events arrive, so on a busy channel it was disconnected after 5 minutes. Now the server sends a ping before it gives up on a client.
- **Built with Blood 0.0.30**: the server program goes from 626 to 446 KB. Speed and memory stay the same.

## 0.1.0, 2027-01-01

First version.

- **Pusher protocol**: public, private and presence channels, client events and signed HTTP publishing. Laravel Echo, Pusher JS and Pusher's PHP library work as they are.
- **Encrypted by itself**: TLS in the server, moved to the kernel where the system allows it. That is what keeps 100,000 connections in 865 MiB.
- **All or nothing**: a message is accepted whole or refused with a 503, also for several channels or a batch.
- **Steady under load**: a client that never stops sending does not block the others, connections that do not finish are limited, and a watchdog stops a server that is stuck, so that Docker or systemd starts it again.
- **One command to start**: `bash up.sh` makes a test certificate and a secret, starts the Docker image and prints the lines for Laravel. There is a systemd unit too.
- **Laravel integration**: an installer that never overwrites your files, and a [guide](laravel/README.md).
- **Benchmarks** against Laravel Reverb, Sockudo, Socket.IO and µWebSockets.js, with [method and raw data](benchmarks/README.md).

What is missing is in the [limitations](README.md#limitations).
