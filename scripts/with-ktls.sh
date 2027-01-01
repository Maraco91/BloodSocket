#!/bin/bash
# Runs a command with the compact profile: kernel TLS required, sends through io_uring.
# usage: scripts/with-ktls.sh command ...
set -euo pipefail
export BS_KTLS=required BS_COMPACT=1 BS_BACKEND=${BS_BACKEND:-uring} BS_FIXED=${BS_FIXED:-1}
exec "$@"
