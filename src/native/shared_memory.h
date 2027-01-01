// The memory shared by all workers and the launcher.
#pragma once
#include <stdatomic.h>
#include <stdint.h>

// Last page of the shared 2 MiB file: Counters (io_uring.c), struct Fast, then one
// progress counter per worker, each on its own cache line.
enum { SHARED_BYTES = 2097152, STATS_AT = SHARED_BYTES - 4096, BEATS_AT = 3072 };

struct Beat {
    _Alignas(64) _Atomic uint64_t value;
};

_Static_assert(BEATS_AT + 16 * sizeof(struct Beat) == 4096, "stats page");
void bs_beat(void);
