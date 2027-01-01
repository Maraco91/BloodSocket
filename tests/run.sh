#!/bin/bash
# Runs one test file against a server with a certificate made for the occasion.
# usage: tests/run.sh protocol|stability|docker|laravel [name of one stability test ...]
set -euo pipefail
cd "$(dirname "$0")/.."
ulimit -n 300000
tmp=$(mktemp -d)
trap 'rm -f "$tmp/cert.pem" "$tmp/key.pem"; rmdir "$tmp"' EXIT
openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 -subj '/CN=localhost' -addext "subjectAltName=IP:127.0.0.1,DNS:localhost" -keyout "$tmp/key.pem" -out "$tmp/cert.pem" 2>/dev/null
export BS_TLS_KEY="$tmp/key.pem" BS_TLS_CERT="$tmp/cert.pem" NODE_EXTRA_CA_CERTS="$tmp/cert.pem"
node "tests/${1:?which test?}.mjs" "${@:2}"
