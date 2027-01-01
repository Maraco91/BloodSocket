#!/bin/bash
# Compiles the C files on their own and tests them between real processes and sockets.
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
for test in shared_ring io_uring_batches io_uring_slow_clients;do
  cc -O2 -Wall -Wextra -Werror "$test.c" -o "$tmp/$test"
done
"$tmp/shared_ring"
export BS_FIXED=1 BS_FILES=4096
for mode in send uring sqpoll;do
  BS_BACKEND=$mode "$tmp/io_uring_batches"
done
BS_BACKEND=sqpoll "$tmp/io_uring_slow_clients"
