#!/bin/bash
# Creates and deletes the three machines of the network benchmark on Scaleway.
# They cost money for as long as they exist: always end with "down".
# usage: bash scaleway.sh up | status | down
# Needs scw, https://github.com/scaleway/scaleway-cli, with a key for a project of its own.
#   SCW_BIN  path of scw     BENCH_ZONE  default it-mil-1     BENCH_STATE  folder for the SSH key
set -euo pipefail
scw=${SCW_BIN:-scw} zone=${BENCH_ZONE:-it-mil-1} region=${BENCH_ZONE:-it-mil-1}; region=${region%-*}
state=${BENCH_STATE:-$HOME/.bloodsocket-bench} tag=bloodsocket-bench
export SCW_DISABLE_CHECK_VERSION=true
project=$("$scw" config get default-project-id | tr -d '\r')
ids(){ "$scw" "$@" -o template='{{ .ID }}' | tr -d '\r'; }
servers(){ ids instance server list zone="$zone" project-id="$project" tags.0=$tag; }
networks(){ ids vpc private-network list region="$region" project-id="$project" tags.0=$tag; }
named(){ "$scw" instance "$1" list zone="$zone" project-id="$project" -o template='{{ .ID }} {{ .Name }}' | tr -d '\r' | awk -v n=$tag '$2 == n {print $1}'; }

case ${1:-} in
up)
  [[ -z $(servers) ]] || { echo 'The machines are already there: see "status".' >&2; exit 1; }
  mkdir -p "$state"; chmod 700 "$state"
  [[ -e $state/key ]] || ssh-keygen -q -t ed25519 -N '' -C bench -f "$state/key"
  # Scaleway's images take the key of a single machine from a tag
  login="AUTHORIZED_KEY=$(tr ' ' '_' < "$state/key.pub" | tr -d '\r\n')"
  # From the internet only SSH gets in. The tests use the two private networks.
  group=$(ids instance security-group create name=$tag inbound-default-action=drop zone="$zone" project-id="$project")
  "$scw" instance security-group create-rule security-group-id="$group" protocol=TCP direction=inbound action=accept dest-port-from=22 zone="$zone" >/dev/null 2>&1
  # On different physical computers, when there is room, so that they do not slow each other down
  apart=$(ids instance placement-group create name=$tag policy-type=max_availability zone="$zone" project-id="$project")
  one=$(ids vpc private-network create name=$tag-1 tags.0=$tag region="$region" project-id="$project")
  two=$(ids vpc private-network create name=$tag-2 tags.0=$tag region="$region" project-id="$project")
  while read -r name type; do
    id=$(ids instance server create name="$name" type="$type" image=debian_trixie root-volume=sbs:20GB ip=ipv4 stopped=true \
      security-group-id="$group" placement-group-id="$apart" tags.0=$tag tags.1="$login" zone="$zone" project-id="$project")
    for network in "$one" "$two"; do "$scw" instance private-network-interface create server-id="$id" private-network-id="$network" zone="$zone" >/dev/null; done
    "$scw" instance server start "$id" zone="$zone" >/dev/null
    echo "$name $type $id"
  done <<'MACHINES'
bench-generator POP2-16C-64G
bench-a POP2-8C-32G
bench-b POP2-8C-32G
MACHINES
  ;;
status)
  "$scw" instance server list zone="$zone" project-id="$project" tags.0=$tag
  "$scw" ipam ip list region="$region" project-id="$project" is-ipv6=false ;;
down)
  for id in $(servers); do "$scw" instance server terminate "$id" with-ip=true with-block=true zone="$zone" >/dev/null && echo "deleted machine $id"; done
  while [[ -n $(servers) ]]; do sleep 5; done
  for id in $(networks); do "$scw" vpc private-network delete "$id" region="$region" >/dev/null && echo "deleted network $id"; done
  for kind in security-group placement-group; do
    for id in $(named $kind); do "$scw" instance $kind delete "$id" zone="$zone" >/dev/null && echo "deleted $kind $id"; done
  done
  # Whatever can still cost money in the project, in this zone. Nothing below means nothing left.
  echo 'Left in the project:'
  for what in 'instance server' 'instance volume' 'instance ip' 'block volume' 'block snapshot'; do
    "$scw" $what list zone="$zone" project-id="$project" -o template='{{ .ID }}' | sed "s/^/  $what /"
  done ;;
*) sed -n 2,7p "$0"; exit 2 ;;
esac
