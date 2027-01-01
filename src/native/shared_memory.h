// The memory shared by all workers and the launcher.
#pragma once
#include <stdatomic.h>
#include <stdint.h>

// The ring (shared_ring.c) is at the start of the shared 2 MiB file, the numbers for
// /metrics (metrics.c) and the counters of IP addresses (addresses.c) before its last page. In the last page: Counters (io_uring.c),
// struct Fast, then one progress counter per worker, each on its own cache line.
enum { SHARED_BYTES = 2097152, STATS_AT = SHARED_BYTES - 4096, BEATS_AT = 3072 };
enum { IP_ROWS = 3, IP_COLUMNS = 65536, IP_BYTES = IP_ROWS * IP_COLUMNS * 4, IP_AT = STATS_AT - IP_BYTES };
enum { METRICS = 16, METRICS_BYTES = 4096, METRICS_AT = IP_AT - METRICS_BYTES };

struct Beat {
    _Alignas(64) _Atomic uint64_t value;
};

_Static_assert(BEATS_AT + 16 * sizeof(struct Beat) == 4096, "stats page");
void bs_beat(void);
