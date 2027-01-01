#!/bin/bash
# Starts BloodSocket and the website on this computer only: http://localhost:4000
# usage: bash website/start.sh     PORT and BS_PORT change the ports
# Certificate and secret are made up for this run and deleted at the end. Ctrl+C stops everything.
set -euo pipefail
cd "$(dirname "$0")/.."
command -v node >/dev/null || . ~/.nvm/nvm.sh
dir=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; wait || true; rm -rf "$dir"' EXIT
trap exit INT TERM
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 30 -subj /CN=localhost \
  -addext subjectAltName=DNS:localhost,IP:127.0.0.1 -keyout "$dir/key.pem" -out "$dir/cert.pem" 2>/dev/null
export PORT="${PORT:-4000}" BS_TLS_CERT="$dir/cert.pem" BS_TLS_KEY="$dir/key.pem" BS_WORKERS="${BS_WORKERS:-2}"
export BS_APP_ID=landing BS_APP_KEY=landing-public BS_APP_SECRET="$(openssl rand -hex 32)"
export BS_ORIGINS="http://localhost:$PORT,http://127.0.0.1:$PORT"
bash bin/start.sh &
node website/server.mjs &
wait -n
