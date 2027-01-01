#!/bin/bash
# Starts one of the compared servers in the foreground, on port 8443 with TLS. Each one
# gets the whole machine: as many processes, or threads, as there are CPUs.
# usage: servers.sh SERVER          started by target.py, settings in env
set -euo pipefail
cd "$(dirname "$0")"
here=$PWD workers=$(nproc)
export PATH="$here/node/bin:$PATH"
all(){ for ((i = 0; i < workers; ++i)); do WORKER=$i WORKERS=$workers "$@" & done; wait -n; exit 1; }

case $1 in
  bloodsocket|bloodsocket-send|bloodsocket-no-ktls)
    export BS_HOST=0.0.0.0 BS_PORT=8443 BS_WORKERS=$workers BS_APP_ID=1 BS_APP_KEY=local
    export BS_ORIGINS=https://bench.test BS_PUBLIC=bench BS_TLS_CERT=$here/cert.pem BS_TLS_KEY=$here/key.pem
    # Compact profile with io_uring; the same with plain sends, as in the Docker image;
    # and the Docker image where kernel TLS is not available.
    case $1 in
      bloodsocket) exec bash bloodsocket/scripts/with-ktls.sh bash bloodsocket/bin/start.sh ;;
      bloodsocket-send) BS_KTLS=required BS_COMPACT=1 BS_BACKEND=send exec bash bloodsocket/bin/start.sh ;;
      *) BS_KTLS=off BS_COMPACT=1 BS_BACKEND=send exec bash bloodsocket/bin/start.sh ;;
    esac ;;
  sockudo)
    # One node, nothing outside its memory. Its limits are raised, the rest is its default.
    export HOST=0.0.0.0 PORT=8443 SSL_ENABLED=true SSL_CERT_PATH=$here/cert.pem SSL_KEY_PATH=$here/key.pem
    export ADAPTER_DRIVER=local CACHE_DRIVER=memory QUEUE_DRIVER=memory APP_MANAGER_DRIVER=memory
    export RATE_LIMITER_ENABLED=false METRICS_ENABLED=false LOG_LEVEL=warn PUSH_ALLOW_MEMORY_DRIVERS=true
    export SOCKUDO_DEFAULT_APP_ID=1 SOCKUDO_DEFAULT_APP_KEY=local SOCKUDO_DEFAULT_APP_SECRET=$BS_APP_SECRET
    export SOCKUDO_DEFAULT_APP_MAX_CONNECTIONS=1000000
    exec ./sockudo ;;
  reverb)
    redis-server --port 6379 --bind 127.0.0.1 --save '' --appendonly no &
    until redis-cli ping >/dev/null 2>&1; do sleep .1; done
    export REVERB_APP_ID=1 REVERB_APP_KEY=local REVERB_APP_SECRET=$BS_APP_SECRET REVERB_SCALING_ENABLED=true
    export BENCH_CERT=$here/cert.pem BENCH_KEY=$here/key.pem APP_ENV=production CACHE_STORE=array
    cd laravel
    all php -d memory_limit=-1 artisan reverb:start --host=0.0.0.0 --port=8443 ;;
  uwebsockets|socketio)
    all node --max-old-space-size=6144 node.cjs "$1" ;;
esac
