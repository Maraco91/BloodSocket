// The optional limit of connections from one IP address, BS_PER_IP, over all workers.
#define _GNU_SOURCE
#include "internal.h"
#include "shared_memory.h"
#include <arpa/inet.h>
#include <limits.h>
#include <netinet/in.h>
#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>

// An address adds one to a counter in every row. Its connections are the smallest of
// its counters: too many only if others share all of them, which is very rare. A key
// picks the counters, so nobody can aim at those of somebody else. No locks, and the
// same memory for one address or a million.
static _Atomic uint32_t (*rows)[IP_COLUMNS];
static uint64_t *marks; // the counters of each connection, 0 when it has none
static const char *secret;
static size_t secret_len;
static EVP_MAC *ip_mac;
static EVP_MAC_CTX *ip_ctx;
static int limit;

int ip_init(void) {
    limit = bs_setting("BS_PER_IP", 0, 0, MAXFD);
    secret = getenv("BS_APP_SECRET");
    if (!limit) return 1;
    // Not a static array: even unused, it moves the others to where Linux gives 2 MiB at a time.
    marks = calloc(MAXFD, sizeof *marks);
    int shared = getenv("BS_RING_ID") != NULL;
    rows = mmap(NULL, IP_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED | (shared ? 0 : MAP_ANONYMOUS), shared ? 3 : -1,
                shared ? IP_AT : 0);
    if (!marks || rows == MAP_FAILED || !secret) return 0;
    ip_mac = EVP_MAC_fetch(NULL, "HMAC", NULL);
    ip_ctx = ip_mac ? EVP_MAC_CTX_new(ip_mac) : NULL;
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, "SHA256", 0),
        OSSL_PARAM_construct_end(),
    };
    secret_len = strlen(secret);
    return ip_ctx && EVP_MAC_init(ip_ctx, (const unsigned char *)secret, secret_len, params);
}

// IPv4, or the first half of IPv6, which is what one customer gets. 0 for this computer:
// the app that publishes may be here, or a proxy with all the clients behind it.
static int address(int fd, unsigned char who[16], struct sockaddr_storage *s) {
    socklen_t n = sizeof *s;
    memset(who, 0, 16);
    if (getpeername(fd, (struct sockaddr *)s, &n)) return 0;
    if (s->ss_family == AF_INET6) {
        struct in6_addr *a = &((struct sockaddr_in6 *)s)->sin6_addr;
        if (IN6_IS_ADDR_LOOPBACK(a)) return 0;
        if (!IN6_IS_ADDR_V4MAPPED(a)) {
            memcpy(who, a, 8);
            return 1;
        }
        memcpy(who + 12, (unsigned char *)a + 12, 4);
    } else if (s->ss_family == AF_INET) {
        struct in_addr *a = &((struct sockaddr_in *)s)->sin_addr;
        memcpy(who + 12, a, 4);
    } else
        return 0;
    return who[12] != 127;
}

static _Atomic uint32_t *counter(uint64_t mark, int row) { return &rows[row][(mark >> (16 * row)) % IP_COLUMNS]; }

void ip_leave(int fd) {
    if (!limit || !marks[fd]) return;
    for (int i = 0; i < IP_ROWS; i++)
        atomic_fetch_sub_explicit(counter(marks[fd], i), 1, memory_order_relaxed);
    marks[fd] = 0;
}

// Before TLS, so that a refused connection costs almost nothing.
int ip_enter(int fd) {
    static time_t last;
    unsigned char who[16], hash[32];
    struct sockaddr_storage peer;
    size_t size = 0;
    unsigned fewest = UINT_MAX;
    if (!limit || !address(fd, who, &peer)) return 1;
    if (!EVP_MAC_init(ip_ctx, (const unsigned char *)secret, secret_len, NULL) ||
        !EVP_MAC_update(ip_ctx, who, sizeof who) ||
        !EVP_MAC_final(ip_ctx, hash, &size, sizeof hash) || size != 32) {
        ERR_clear_error();
        return 0;
    }
    memcpy(&marks[fd], hash, sizeof marks[fd]);
    marks[fd] |= 1ULL << 63;
    for (int i = 0; i < IP_ROWS; i++) {
        unsigned before = atomic_fetch_add_explicit(counter(marks[fd], i), 1, memory_order_relaxed);
        if (before < fewest) fewest = before;
    }
    if (fewest < (unsigned)limit) return 1;
    ip_leave(fd);
    time_t now = time(NULL);
    if (now - last >= 60) {
        char text[INET6_ADDRSTRLEN] = "?";
        if (peer.ss_family == AF_INET6)
            inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&peer)->sin6_addr, text, sizeof text);
        else if (peer.ss_family == AF_INET)
            inet_ntop(AF_INET, &((struct sockaddr_in *)&peer)->sin_addr, text, sizeof text);
        last = now;
        fprintf(stderr, "connection refused: %s already has %d, see BS_PER_IP\n", text, limit);
    }
    return 0;
}
