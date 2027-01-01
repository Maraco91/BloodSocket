# Runs the binaries of this package. Debian 13 has OpenSSL 3.5, which hands both
# TLS directions to the kernel: the compact profile needs that.
FROM debian:trixie-slim
LABEL org.opencontainers.image.source=https://github.com/Maraco91/bloodsocket \
      org.opencontainers.image.description="Pusher-compatible WebSocket server"
RUN apt-get update \
 && apt-get install -y --no-install-recommends libssl3t64 openssl \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /opt/bloodsocket
COPY --chmod=755 bin/bloodsocket bin/launcher bin/start.sh ./
COPY LICENSE LICENSE-Blood ./
# Docker's default seccomp profile refuses io_uring, so the image uses send.
ENV BS_HOST=0.0.0.0 BS_PORT=8443 BS_COMPACT=1 BS_BACKEND=send
USER 10001
EXPOSE 8443
HEALTHCHECK --interval=10s --timeout=5s --start-period=10s --start-interval=1s \
  CMD printf 'GET /healthz HTTP/1.1\r\nHost: localhost\r\n\r\n' | timeout 4 openssl s_client -quiet -connect "127.0.0.1:$BS_PORT" 2>/dev/null | grep -q '"ok":true'
ENTRYPOINT ["bash", "start.sh"]
