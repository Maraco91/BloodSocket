#!/bin/bash
# Starts BloodSocket with Docker. The first time it makes a test certificate, a secret and
# a settings file, .env, and it never overwrites them. Run it again after a change to .env.
# usage: bash up.sh [address of your app ...]     default: where "php artisan serve" listens
set -euo pipefail
cd "$(dirname "$0")"
umask 077
unset "${!BS_@}"   # settings come from .env only, not from this shell
fail(){ echo "$*" >&2; exit 1; }
[[ $(uname -sm) == 'Linux x86_64' ]] || fail 'BloodSocket needs 64-bit Linux on x86. On Windows, run this in WSL.'
for tool in docker openssl; do command -v "$tool" >/dev/null || fail "Install $tool first."; done
docker compose version >/dev/null 2>&1 || fail 'Docker Compose is missing: install the docker-compose-plugin package.'
docker info >/dev/null 2>&1 || fail 'Docker does not answer. Is it running, and is this user allowed to use it?'

# The server never runs as root, even when this script does.
owner=$(id -u):$(id -g)
if ((EUID == 0)); then owner=10001:10001; fi

origins=
for address in "${@:-http://localhost:8000}"; do
  address=${address%/}
  [[ $address =~ ^https?://[A-Za-z0-9.-]+(:[0-9]{1,5})?$ ]] || fail "Not an address like http://localhost:8000: $address"
  origins+="${origins:+,}$address"
done
if (($# == 0)); then origins+=,http://127.0.0.1:8000; fi

if [[ ! -e .env ]]; then
  cat > .env <<SETTINGS
# Made by up.sh. After a change, run "bash up.sh" again.
BS_APP_ID=app
BS_APP_KEY=app-key
BS_APP_SECRET=$(openssl rand -hex 32)
# Addresses of your pages, as the browser shows them, separated by commas
BS_ORIGINS=$origins
# Channels that anyone may listen to, separated by commas
BS_PUBLIC=news
# 127.0.0.1:8443 answers this computer only, 8443 answers everyone
BS_LISTEN=127.0.0.1:8443
# User and group the server runs as. They must be able to read the certs folder
BS_USER=$owner
SETTINGS
elif (($#)); then
  echo 'Your .env is already there and stays as it is. To change the addresses, edit BS_ORIGINS in it.'
fi
if [[ ! -e certs/fullchain.pem && ! -e certs/privkey.pem ]]; then
  mkdir -p certs
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 365 -subj /CN=localhost \
    -addext subjectAltName=DNS:localhost,IP:127.0.0.1 -keyout certs/privkey.pem -out certs/fullchain.pem 2>/dev/null
  if ((EUID == 0)); then chown -R "$owner" certs; fi
fi
[[ -e certs/fullchain.pem && -e certs/privkey.pem ]] || fail 'certs/ needs both fullchain.pem and privkey.pem.'
openssl x509 -in certs/fullchain.pem -noout -checkend 0 >/dev/null || fail 'The certificate in certs/ has expired.'

echo 'Building and starting. The first time takes a little longer.'
docker compose --progress quiet build
value(){ sed -n "s/^$1=//p" .env | tail -1; }
listen=$(value BS_LISTEN) port=${listen##*:}
docker compose --progress quiet up -d --wait || {
  docker compose logs --tail 20
  fail "BloodSocket did not start. If port $port is taken, change BS_LISTEN in .env and run this again."
}

host=$(openssl x509 -in certs/fullchain.pem -noout -ext subjectAltName 2>/dev/null | grep -o 'DNS:[^, ]*' | head -1 | cut -c5-) || true
if [[ -z $host || $host == \** ]]; then host=YOUR-DOMAIN; fi
echo "
BloodSocket is running on https://$host:$port

Put these lines in the .env of your Laravel app, in place of BROADCAST_CONNECTION:

BROADCAST_CONNECTION=bloodsocket
BLOOD_APP_ID=$(value BS_APP_ID)
BLOOD_APP_KEY=$(value BS_APP_KEY)
BLOOD_APP_SECRET=$(value BS_APP_SECRET)
BLOOD_HOST=$host
VITE_BLOOD_APP_KEY=$(value BS_APP_KEY)
VITE_BLOOD_HOST=$host"
if [[ $port != 8443 ]]; then echo "BLOOD_PORT=$port
VITE_BLOOD_PORT=$port"; fi
if [[ $host == localhost ]]; then
  echo "BLOOD_CA=$PWD/certs/fullchain.pem"
  if command -v wslpath >/dev/null; then echo "# If PHP runs on Windows: BLOOD_CA=$(wslpath -m "$PWD/certs/fullchain.pem")"; fi
  echo "
Then open https://localhost:$port/healthz in your browser and accept the test certificate."
fi
if [[ ! -e /proc/net/tls_stat ]]; then echo '
Optional: kernel TLS makes connections use less memory. Update the kernel first: see docs/deployment.md.'; fi
