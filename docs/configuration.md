# Configuration

Everything is set through environment variables. These are the ones you normally need:

| Variable | Default | Description |
|---|---|---|
| `BS_TLS_CERT`, `BS_TLS_KEY` | required | PEM certificate chain and private key. [Renewed files](deployment.md#renewing-the-certificate) need no restart |
| `BS_APP_ID`, `BS_APP_KEY` | required | App identifiers, as in Pusher. The key is public |
| `BS_APP_SECRET` | required | Signing secret, at least 32 bytes |
| `BS_ORIGINS` | required | Allowed page origins, comma separated, no spaces, as in `https://shop.example.org`. The log names the ones that are refused. Clients that send no `Origin` header are accepted |
| `BS_PUBLIC` | none | Public channels that anyone with the key may join, comma separated. A `*` at the end stands for any ending: `chat.*` allows `chat.42`. It never opens private or presence channels |
| `BS_HOST` | `127.0.0.1` | IP address to listen on. The Docker image uses `0.0.0.0` |
| `BS_PORT` | `8443` | Port for both HTTPS and WSS. With Docker, change `BS_LISTEN` instead |
| `BS_WORKERS` | `4` | Worker processes, 1 to 16. One per CPU is a good choice under heavy load, and what the benchmarks use |
| `BS_NOFILE` | `300000` | File descriptors per worker, one per connection, capped by the hard limit |
| `BS_PENDING` | `8192` | Connections still in handshake or request, for the whole group |
| `BS_METRICS_TOKEN` | none | Turns on [`GET /metrics`](deployment.md#metrics) for whoever sends this token, at least 16 characters |
| `BS_PER_IP` | `0` | Connections that one IP address may have at the same time, over all workers. `0` means no limit. An IPv6 network (/64) counts as one address. Offices and mobile networks share one address among many people, so stay high. Connections from this computer do not count, except with Docker: there they all show up with one address of Docker's, and so do the clients that come over IPv6. Leave it off where the server does not see the real addresses: behind a proxy on another machine, with rootless Docker or with Docker Desktop |
| `BS_SILENCE` | `90` | Seconds without a word from a client before it is disconnected and leaves its presence channels, 30 to 3600. The server sends a ping after half to two thirds of them, not to everyone at the same time. Raise it if clients often lose the network for longer |
| `BS_WATCHDOG` | `5` | Seconds without progress before a stuck worker brings the group down. Minimum 2, or 0 to disable |

## Kernel TLS and io_uring

The defaults are right for most installations.

| Variable | Default | Description |
|---|---|---|
| `BS_KTLS` | `auto` | `auto` uses the directions that are available, `off` keeps TLS in OpenSSL, `required` refuses connections without kernel transmit |
| `BS_COMPACT` | `0`, `1` in Docker | Frees the OpenSSL state after the WebSocket upgrade. See [the compact profile](architecture.md#the-compact-profile) |
| `BS_BACKEND` | `auto`, `send` in Docker | `auto` tries io_uring and falls back to `send`. `uring` and `sqpoll` require it. Docker's default seccomp profile blocks io_uring |
| `BS_FIXED` | `1` | Registers sockets with io_uring |
| `BS_FILES` | 131072 / workers + 1024 | Size of that table per worker. Kernel TLS connections beyond it are refused |
| `BS_DEPTH`, `BS_WINDOW` | `256`, `4` | Sends per batch and batches in flight. Powers of two, up to 256 and 8 |
| `BS_RECORDS` | `8388608` | TLS records sent on a connection before it is renewed. Each one gets a random limit between this value and twice as much |

## Settings of the Docker setup

`up.sh` writes these to `.env` next to the ones above. Only `compose.yaml` reads them.

| Variable | Default | Description |
|---|---|---|
| `BS_LISTEN` | `127.0.0.1:8443` | Address and port on the host. `8443` alone answers everyone |
| `BS_USER` | Your user and group | Who the server runs as. It must be able to read `certs/` |
