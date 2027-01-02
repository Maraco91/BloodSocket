// The ring in shared memory that carries every message from one worker to all.
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "shared_memory.h"

// Anonymous zero-filled file (fd 3) and one semaphore eventfd per reader (4+i).
// Identical layout in all Linux x86-64 workers. No pointers stored in the mapping.
// A message takes as many consecutive slots as it needs. Only the first holds its
// length. MESSAGE covers 100 channel names and 10 KB of data at their worst.
enum { MAX_WORKERS = 16, SLOTS = 128, PAYLOAD = 8192, MESSAGE = 10 * PAYLOAD };

typedef struct {
    _Alignas(64) _Atomic uint64_t value;
} Cursor;

typedef struct {
    uint32_t len;
    unsigned char data[PAYLOAD];
} Slot;

typedef struct {
    _Alignas(64) _Atomic unsigned gate;
    Cursor tail, read[MAX_WORKERS];
    Slot slots[SLOTS];
} Shared;

_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 && ATOMIC_INT_LOCK_FREE == 2, "atomic support");
_Static_assert((SLOTS & (SLOTS - 1)) == 0, "power of two slots");
_Static_assert(sizeof(Shared) <= METRICS_AT, "file size");
static Shared *q;
static int me, count, signals[MAX_WORKERS];
static struct Beat alone, *beat = &alone;

// Progress of this event loop, read by the supervisor. Called once per turn, per
// ring message and per broadcast recipient: one turn can hold many long
// broadcasts, so a mark per turn alone would condemn a healthy worker.
void bs_beat(void) {
    uint64_t n = atomic_load_explicit(&beat->value, memory_order_relaxed);
    atomic_store_explicit(&beat->value, n + 1, memory_order_relaxed);
}

int32_t bs_open(void) {
    char *id = getenv("BS_RING_ID"), *n = getenv("BS_RING_SIZE");
    if (id && n) {
        me = atoi(id);
        count = atoi(n);
        struct stat st;
        if (count < 1 || count > MAX_WORKERS || me < 0 || me >= count || fstat(3, &st) ||
            st.st_size < SHARED_BYTES)
            return -1;
        // Populate now: a first-touch page fault inside the gate outlasts its spin.
        q = mmap(NULL, sizeof(*q), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, 3, 0);
        char *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, 3, STATS_AT);
        if (page == MAP_FAILED) return -1;
        beat = (struct Beat *)(page + BEATS_AT) + me;
        for (int i = 0; i < count; i++) signals[i] = 4 + i;
    } else {
        me = 0;
        count = 1;
        q = mmap(NULL, sizeof(*q), PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_SHARED | MAP_POPULATE, -1, 0);
        signals[0] = eventfd(0, EFD_SEMAPHORE | EFD_NONBLOCK | EFD_CLOEXEC);
    }
    if (q == MAP_FAILED || signals[me] < 0) return -1;
    return signals[me];
}

static unsigned slots(size_t n) { return (unsigned)((n + PAYLOAD - 1) / PAYLOAD); }

// All the messages or none: 1 published, 0 no room now, -1 can never fit.
// ends[i] is where message i stops in src. The readers see one tail update.
int32_t bs_send_all(const unsigned char *src, size_t n, const uint32_t *ends, size_t messages) {
    unsigned need = 0;
    size_t from = 0;
    for (size_t i = 0; i < messages; i++) {
        if (ends[i] <= from || ends[i] > n || ends[i] - from > MESSAGE) return -1;
        need += slots(ends[i] - from);
        if (need > SLOTS) return -1;
        from = ends[i];
    }
    if (!messages || from != n) return -1;
    // Bounded try-lock. A failed operation has not reserved a slot. Yield now
    // and then: the owner may be waiting for this very CPU.
    unsigned tries = 0;
    while (atomic_load_explicit(&q->gate, memory_order_relaxed) ||
           atomic_exchange_explicit(&q->gate, 1, memory_order_acquire)) {
        if (++tries == 256 * 64) return 0;
        if ((tries & 255u) == 0)
            sched_yield();
        else
            __builtin_ia32_pause();
    }
    uint64_t t = atomic_load_explicit(&q->tail.value, memory_order_relaxed);
    for (int i = 0; i < count; i++) {
        if (t - atomic_load_explicit(&q->read[i].value, memory_order_acquire) + need > SLOTS) {
            atomic_store_explicit(&q->gate, 0, memory_order_release);
            return 0;
        }
    }
    from = 0;
    for (size_t i = 0; i < messages; i++) {
        size_t left = ends[i] - from;
        q->slots[t & (SLOTS - 1)].len = (uint32_t)left;
        while (left) {
            size_t part = left < PAYLOAD ? left : PAYLOAD;
            memcpy(q->slots[t++ & (SLOTS - 1)].data, src + from, part);
            from += part;
            left -= part;
        }
    }
    atomic_store_explicit(&q->tail.value, t, memory_order_release);
    atomic_store_explicit(&q->gate, 0, memory_order_release);
    for (int k = 1; k <= count; k++) {
        int dst = (me + k) % count;
        int rc;
        do rc = eventfd_write(signals[dst], messages);
        while (rc && errno == EINTR);
        if (rc) abort(); // notification failure invalidates the group
    }
    return 1;
}

int32_t bs_send(const unsigned char *src, size_t n) {
    uint32_t end = (uint32_t)n;
    return n > MESSAGE ? -1 : bs_send_all(src, n, &end, 1);
}

uint64_t bs_next(unsigned char *dst, size_t cap) {
    uint64_t r = atomic_load_explicit(&q->read[me].value, memory_order_relaxed);
    if (atomic_load_explicit(&q->tail.value, memory_order_acquire) == r) return 0;
    eventfd_t one;
    int rc;
    do rc = eventfd_read(signals[me], &one);
    while (rc && errno == EINTR);
    if (rc && errno == EAGAIN) return 0;
    if (rc) abort();
    bs_beat();
    size_t n = q->slots[r & (SLOTS - 1)].len;
    if (!n || n > cap || n > MESSAGE) abort();
    for (size_t at = 0; at < n; at += PAYLOAD)
        memcpy(dst + at, q->slots[r++ & (SLOTS - 1)].data, n - at < PAYLOAD ? n - at : PAYLOAD);
    atomic_store_explicit(&q->read[me].value, r, memory_order_release);
    return n;
}
