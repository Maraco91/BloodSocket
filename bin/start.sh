#!/bin/bash
# Checks the settings and starts the server that is next to this file.
set -euo pipefail
: "${BS_TLS_CERT:?}" "${BS_TLS_KEY:?}" "${BS_APP_ID:?}" "${BS_APP_KEY:?}" "${BS_APP_SECRET:?}" "${BS_ORIGINS:?}"
export BS_TLS_CERT=$(realpath -s "$BS_TLS_CERT") BS_TLS_KEY=$(realpath -s "$BS_TLS_KEY")
cd "$(dirname "$0")"
export BS_PORT="${BS_PORT:-8443}" BS_WORKERS="${BS_WORKERS:-4}"
fail(){ echo "$*" >&2; exit 2; }
((${#BS_APP_SECRET} >= 32)) || fail 'BS_APP_SECRET must be at least 32 bytes'
[[ -z ${BS_METRICS_TOKEN:-} || ${#BS_METRICS_TOKEN} -ge 16 ]] || fail 'BS_METRICS_TOKEN must be at least 16 characters'
[[ $BS_PORT =~ ^[1-9][0-9]{0,4}$ && $BS_PORT -le 65535 ]] || fail 'BS_PORT must be between 1 and 65535'
[[ $BS_WORKERS =~ ^([1-9]|1[0-6])$ ]] || fail 'BS_WORKERS must be between 1 and 16'
# Every connection needs a descriptor. Raise the soft limit, never the hard one.
hard=$(ulimit -Hn) files=${BS_NOFILE:-300000}
[[ $files =~ ^[1-9][0-9]{0,8}$ ]] || fail 'BS_NOFILE must be a positive number'
if [[ $hard != unlimited ]] && ((files > hard));then files=$hard;fi
ulimit -Sn "$files"
if ((files < 4096));then echo "Only $files descriptors per worker, about one per connection" >&2;fi
if [[ ${BS_COMPACT:-0} == 1 && ! -e /proc/net/tls_stat ]];then
  echo "Kernel TLS is not loaded, connections will use more memory: see docs/deployment.md" >&2
fi
exec ./launcher
