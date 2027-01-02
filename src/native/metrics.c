// The numbers behind GET /metrics: one row per worker in shared memory. Only its own
// worker writes a row, so nobody waits, and the page that is asked for adds them up.
#define _GNU_SOURCE
#include "internal.h"
#include "shared_memory.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>

typedef struct {
    _Alignas(64) _Atomic uint64_t value[METRICS];
} Row;

_Static_assert(sizeof(Row) * 16 <= METRICS_BYTES, "metrics page");
static Row alone, *rows = &alone, *mine = &alone;
static int workers = 1;
static const char *token;
static size_t token_len;

int metrics_init(void) {
    token = getenv("BS_METRICS_TOKEN");
    token_len = token ? strlen(token) : 0;
    if (token_len && token_len < 16) {
        fputs("BS_METRICS_TOKEN must be at least 16 characters\n", stderr);
        return 0;
    }
    if (!getenv("BS_RING_ID")) return 1;
    workers = bs_setting("BS_RING_SIZE", 1, 1, 16);
    rows = mmap(NULL, METRICS_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, 3, METRICS_AT);
    if (rows == MAP_FAILED) return 0;
    mine = rows + bs_setting("BS_RING_ID", 0, 0, workers - 1);
    return 1;
}

void bs_gauge(uint32_t what, uint64_t n) {
    if (what < METRICS) atomic_store_explicit(&mine->value[what], n, memory_order_relaxed);
}

void bs_count(uint32_t what, uint64_t n) {
    if (what < METRICS) bs_gauge(what, atomic_load_explicit(&mine->value[what], memory_order_relaxed) + n);
}

uint64_t bs_total(uint32_t what) {
    uint64_t sum = 0;
    for (int i = 0; i < workers && what < METRICS; i++)
        sum += atomic_load_explicit(&rows[i].value[what], memory_order_relaxed);
    return sum;
}

// The Authorization header: 1 right, 0 wrong, -1 when the page is off.
int32_t bs_reader(const unsigned char *header, size_t n) {
    if (!token_len) return -1;
    return n == 7 + token_len && !strncasecmp((const char *)header, "Bearer ", 7) &&
           !CRYPTO_memcmp(header + 7, token, token_len);
}
