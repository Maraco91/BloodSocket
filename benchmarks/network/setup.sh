#!/bin/bash
# Prepares a fresh Debian 13 machine. Run as root, from the folder with these files.
# usage: bash setup.sh generator
#        bash setup.sh target ADDRESS       the private address the agent listens on
# Next to this script: bloodsocket/ with bin/ and scripts/, and for the generator load.
set -euo pipefail
trap 'echo "setup.sh stopped at line $LINENO: $BASH_COMMAND" >&2' ERR
cd "$(dirname "$0")"
node=26.15.1 node_sum=382e7f8a496c242fcfa2063d23d7904cb5b0629a6cb059e26548f047511e41ae
sockudo=5.3.0 sockudo_sum=cf815ea065659b352f09532a8e4049cda19089202a8ff7ae996558d7d965e9e5
uws=20.72.0 socketio=4.8.4 laravel=13 reverb=1.15.0 ev=1.3.1
export DEBIAN_FRONTEND=noninteractive COMPOSER_ALLOW_SUPERUSER=1 COMPOSER_NO_INTERACTION=1
[[ $(id -u) == 0 && ${1:-} =~ ^(generator|target)$ ]] || { sed -n 2,5p "$0"; exit 2; }

apt-get update -qq
apt-get install -y -qq --no-install-recommends ca-certificates curl iproute2 iperf3 procps >/dev/null
mkdir -p /etc/sysctl.d
cat > /etc/sysctl.d/90-bench.conf <<'SYSCTL'
net.ipv4.ip_local_port_range = 1024 65535
net.ipv4.tcp_max_syn_backlog = 65535
net.core.somaxconn = 65535
SYSCTL
sysctl -q -p /etc/sysctl.d/90-bench.conf
if [[ $1 == generator ]]; then exit; fi

apt-get install -y -qq --no-install-recommends xz-utils unzip openssl python3 kmod redis-server \
  composer php8.4-cli php8.4-curl php8.4-mbstring php8.4-sqlite3 php8.4-xml php8.4-dev php-pear make gcc >/dev/null
systemctl disable -q --now redis-server
if ! modprobe tls 2>/dev/null && [[ ! -e /proc/net/tls_stat ]]; then
  echo 'This system does not load kernel TLS. Many block it because of CVE-2026-145930, which lets a
local user become root. If the running kernel has the fix, on Debian 13 from 6.12.122-1, remove
the block and run this again:' >&2
  grep -rs 'install tls' /etc/modprobe.d /usr/lib/modprobe.d >&2 || true
  exit 1
fi

fetch(){ curl -fsSL --retry 3 -o "$3" "$1"; echo "$2  $3" | sha256sum -c --quiet; }
fetch "https://nodejs.org/dist/v$node/node-v$node-linux-x64.tar.xz" $node_sum node.tar.xz
mkdir -p node && tar xJf node.tar.xz -C node --strip-components 1
PATH=$PWD/node/bin:$PATH npm install --silent --no-audit --no-fund --ignore-scripts "socket.io@$socketio" \
  "uWebSockets.js@https://github.com/uNetworking/uWebSockets.js/archive/refs/tags/v$uws.tar.gz"
fetch "https://github.com/sockudo/sockudo/releases/download/v$sockudo/sockudo-v$sockudo-x86_64-unknown-linux-gnu.tgz" $sockudo_sum sockudo.tgz
tar xzf sockudo.tgz sockudo

# PHP needs an event extension to hold more than 1,024 connections
if ! php -m | grep -qx ev; then
  printf '\n\n\n' | pecl install -s "ev-$ev" >/dev/null
  echo extension=ev.so > /etc/php/8.4/cli/conf.d/30-ev.ini
fi
if [[ ! -e laravel/artisan ]]; then
  composer create-project -q --no-scripts "laravel/laravel:^$laravel" laravel
  composer require -q -d laravel "laravel/reverb:$reverb"
  cp laravel/.env.example laravel/.env && php laravel/artisan key:generate -q
fi
cp reverb.php laravel/config/reverb.php

openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 30 -subj /CN=bench.test \
  -addext subjectAltName=DNS:bench.test -keyout key.pem -out cert.pem 2>/dev/null
cat > versions.json <<VERSIONS
{"bloodsocket": "0.1.0", "sockudo": "$sockudo", "reverb": "$reverb", "uwebsockets": "$uws", "socketio": "$socketio",
 "laravel": "$(php laravel/artisan --version | grep -o '[0-9.]*$')", "php": "$(php -r 'echo PHP_VERSION;')", "ev": "$ev", "node": "$node",
 "redis": "$(redis-server --version | grep -o 'v=[0-9.]*' | cut -c3-)", "openssl": "$(openssl version | cut -d' ' -f2)"}
VERSIONS
systemctl stop bench-agent 2>/dev/null || true
systemd-run --quiet --collect --unit=bench-agent python3 "$PWD/target.py" "$2"
cat versions.json
