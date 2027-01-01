#!/bin/bash
# Runs on the generator: every server on every target, one at a time. A target goes
# through the list forwards or backwards, so that a drift over time does not favour anyone.
# usage: series.sh CLIENTS EVENTS OUT TARGET ...
#   OUT      folder for the results
#   TARGET   name:forward|backward:address[,address ...]
set -euo pipefail
cd "$(dirname "$0")"
clients=$1 events=$2 out=$3; shift 3
servers=(${SERVERS:-bloodsocket bloodsocket-send bloodsocket-no-ktls uwebsockets sockudo socketio reverb})
set -a; . ./env; set +a
ulimit -n 1048576
mkdir -p "$out"
failed=0
for target in "$@"; do
  IFS=: read -r name order addresses <<<"$target"
  list=("${servers[@]}")
  if [[ $order == backward ]]; then list=($(printf '%s\n' "${servers[@]}" | tac)); fi
  for server in "${list[@]}"; do
    result=$out/$server-$clients-$name-$order
    echo "== $(date -u +%T) $server on $name, $clients clients"
    # A server that cannot do it is a result too: note it and go on.
    if ! timeout 900 ./load "$server" "$addresses" "$clients" "$events" "$result" 2>&1 | tee "$result.log"; then
      failed=$((failed + 1)); echo "FAILED $server on $name"
      curl -fsS -m 60 "http://${addresses%%,*}:9100/stop" >/dev/null || true
    fi
  done
done
echo "== $(date -u +%T) finished, $failed failed"
