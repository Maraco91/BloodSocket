# Going online

BloodSocket needs a certificate that browsers trust, a port that they can reach, and the address of your site. It is experimental: read the [limitations](../README.md#limitations) and try it in staging first.

## With Docker

Put your own `fullchain.pem` and `privkey.pem` in `certs/`, readable by the user in `BS_USER`. In `.env`, set `BS_LISTEN=8443` and put your site in `BS_ORIGINS`, then run `bash up.sh`. With Certbot, copy the files with `cp -L`, because the ones in `live/` are symbolic links. After each renewal, copy them again.

Then, in your Laravel app, paste the new lines that `up.sh` prints, remove `BLOOD_CA` and build the assets again.

`compose.yaml` and `up.sh` are all that a server needs. The image of each version is on GitHub, and it is built from `bin/` only when it cannot be downloaded. GitHub builds it again every Monday with Debian's security updates. To get them:

```bash
docker compose pull && bash up.sh
```

The container in `compose.yaml` is read-only, has no capabilities and runs as an unprivileged user. If a worker dies the container exits and the restart policy brings it back.

## Renewing the certificate

Put the new files in place of the old ones. Within a few seconds new connections get the new certificate, and the clients that are already connected stay connected. The log says `certificate renewed`.

If the new files cannot be used, for example because the key belongs to another certificate, the old one stays in use and the log says why.

## Kernel TLS

With the `tls` module of Linux, a connection takes about 9 KiB of the machine's memory instead of 26. Without it BloodSocket works the same and uses more memory.

**Update the kernel before you load it.** [CVE-2026-145930](https://www.openwall.com/lists/oss-security/2026/12/16/3), published in December 2026, lets any local user become root through this module, also from inside a container. The fix is in Linux 6.1.195, 6.6.165, 6.12.122, 6.18.68 and 7.3.9, and in Debian 13 from 6.12.122-1. Ubuntu 22.04, 24.04 and 26.04 [did not have it yet](https://ubuntu.com/security/CVE-2026-145930) on 1 January 2027. Some providers block the module for this reason: leave the block in place until the running kernel has the fix.

Compare `uname -r` with your distribution's notice, then:

```bash
sudo modprobe tls                                            # now
echo tls | sudo tee /etc/modules-load.d/bloodsocket.conf     # at every boot
```

## Without Docker

The programs in `bin/` are for x86-64 and need glibc 2.38 and OpenSSL 3, for example Ubuntu 24.04 or Debian 13. Check them and start the server:

```bash
(cd bin && sha256sum -c SHA256SUMS)
export BS_TLS_CERT=/path/to/fullchain.pem BS_TLS_KEY=/path/to/privkey.pem
export BS_APP_ID=shop BS_APP_KEY=shop-public BS_APP_SECRET="$(openssl rand -hex 32)"
export BS_ORIGINS=https://shop.example.org
bash bin/start.sh
```

Without `BS_HOST` it answers this computer only. Every setting is in [configuration](configuration.md).

## With systemd

[`deploy/bloodsocket.service`](../deploy/bloodsocket.service) expects the programs in `/opt/bloodsocket/bin` and restarts them with growing pauses, which needs systemd 254 or newer. Put the `BS_*` variables, except the two certificate paths, in a file named `env`, one per line:

```bash
sudo useradd --system --shell /usr/sbin/nologin bloodsocket
sudo install -d /opt/bloodsocket/bin
sudo install bin/bloodsocket bin/launcher bin/start.sh /opt/bloodsocket/bin/
sudo install -d -m 0750 -g bloodsocket /etc/bloodsocket
sudo install -m 0600 env /etc/bloodsocket/
sudo install -m 0640 -g bloodsocket fullchain.pem privkey.pem /etc/bloodsocket/
sudo install -m 0644 deploy/bloodsocket.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now bloodsocket
```

After a renewal, run the line with the two `.pem` files again. There is nothing to restart.

## Stopping and restarting

`docker compose restart`, `systemctl restart bloodsocket` and Ctrl-C stop the server in order. It refuses new connections, delivers every event that it has accepted, and then closes the clients with code 1001, spread over a second. Pusher JS comes back by itself one second after that. The stop takes about a second and a half, 4 seconds at most, and a client that is too slow to take its last events in that time loses them.

Publications fail while the server is down. Send them from a queued job that tries again.

## Watching it

`GET /healthz` returns `{"ok":true}` from whichever worker accepted the connection.

The group lives and dies together. When a worker exits, or makes no progress for `BS_WATCHDOG` seconds, the supervisor stops all of them and exits with code 1. This keeps presence consistent: no worker is left with members that another one has forgotten. Clients are disconnected and Pusher JS reconnects by itself. In the tests the service is back about 2 seconds after a killed worker and about 6 seconds after a frozen one.

## Metrics

Set `BS_METRICS_TOKEN`, for example to the output of `openssl rand -hex 32`, and `GET /metrics` gives the numbers of all the workers together, in the format of [Prometheus](https://prometheus.io). Without the variable the page answers 404. It never contains names of channels or addresses.

```yaml
scrape_configs:
  - job_name: bloodsocket
    scheme: https
    authorization:
      credentials: <BS_METRICS_TOKEN>
    static_configs:
      - targets: [socket.example.org:8443]
```

| Metric, after `bloodsocket_` | Meaning |
|---|---|
| `connections` | Open WebSocket connections |
| `unfinished_connections` | Connections still in handshake or request. The limit is `BS_PENDING` |
| `publications_total{status}` | [Answers to publish requests](protocol.md#answers-to-a-publish-request). Many 503 mean that the server is too busy |
| `sends_total{result}` | Events sent, one for each client. `written`: handed to the system at once, which does not say that the client has received it. `queued`: the client is behind, and the event waits |
| `dropped_clients_total{reason}` | `slow`: more than 128 KiB were waiting for the client. `silent`: nothing from it for `BS_SILENCE` seconds |
| `refused_connections_total{reason}` | `origin`: the page is not in `BS_ORIGINS`. `per_ip`: over `BS_PER_IP`. `pending`: unfinished, closed to make room for others |

The counters start from zero when the server starts.
