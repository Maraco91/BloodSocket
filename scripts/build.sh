#!/bin/bash
# Compiles the server into bin/, after checking and testing the Blood code.
# Needs Blood 0.0.28, a C compiler and the OpenSSL 3 headers (libssl-dev).
set -euo pipefail
cd "$(dirname "$0")/.."
blood check
blood test
blood build --release -o bin/bloodsocket
cc -std=c11 -O2 -Wall -Wextra -Werror src/native/launcher.c -o bin/launcher
(cd bin && sha256sum bloodsocket launcher > SHA256SUMS)
