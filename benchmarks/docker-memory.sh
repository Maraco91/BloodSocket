#!/bin/bash
# Memory of the container image with many TLS clients, kernel memory included.
# usage: benchmarks/docker-memory.sh [clients] [docker run options for the server]
#   bash benchmarks/docker-memory.sh 100000 --memory 512m --memory-swap 512m
#   bash benchmarks/docker-memory.sh 10000 -e BS_COMPACT=0
# Needs Docker, the tls kernel module and about 3 GiB of RAM for 100000 clients.
set -euo pipefail
cd "$(dirname "$0")/.."
clients=${1:-100000}; shift || true
tmp=$(mktemp -d) id=
trap '[ -z "$id" ] || docker rm -f "$id" >/dev/null; rm -r "$tmp"' EXIT
openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 -subj /CN=localhost \
  -addext subjectAltName=IP:127.0.0.1 -keyout "$tmp/key.pem" -out "$tmp/cert.pem" 2>/dev/null
cp benchmarks/docker-memory-clients.py "$tmp/clients.py"
docker build -q -t bloodsocket:bench . >/dev/null
secret=$(openssl rand -hex 32)
id=$(docker run -d --read-only --cap-drop ALL --security-opt no-new-privileges --user "$(id -u):$(id -g)" \
  --ulimit nofile=300000:300000 -v "$tmp:/certs:ro" -e BS_TLS_CERT=/certs/cert.pem -e BS_TLS_KEY=/certs/key.pem \
  -e BS_APP_ID=bench -e BS_APP_KEY=bench -e BS_APP_SECRET="$secret" -e BS_ORIGINS=https://bench.test -e BS_PUBLIC=news \
  "$@" bloodsocket:bench)
# The clients share the network and process namespaces of the server, not its
# memory group: they connect over loopback and read the server's counters.
docker run --rm --network "container:$id" --pid "container:$id" --cap-add SYS_PTRACE \
  --ulimit nofile=300000:300000 -v "$tmp:/w:ro" -e BS_APP_SECRET="$secret" python:3-slim \
  python3 -B /w/clients.py "$clients"
[ "$(docker inspect -f '{{.State.Running}}' "$id")" = true ] || { docker logs "$id"; exit 1; }
