// Sends one frame to many sockets through io_uring. Without io_uring, plain send.
#define _GNU_SOURCE
#include <linux/io_uring.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "internal.h"
#include "shared_memory.h"

enum { DEPTH = 256, MAX_WINDOW = 8, MAX_OUT = DEPTH * MAX_WINDOW };

typedef struct {
    uint64_t completed, enters, pending, failed, batches, backend, depth, full;
    uint64_t fixed_sends, attached, detached, overlap, peak, sqpoll, waits, wakes;
} Counters;

_Static_assert(sizeof(Counters) == 128, "stats slot");
static Counters local, *stats = &local;
static int ringfd = -1, fixed, sqpoll;
static unsigned *shead, *stail, *sflags, *chead, *ctail, *indices, smask, cmask;
static unsigned depth, window, limit, nfiles, outstanding;
static struct io_uring_sqe *sq;
static struct io_uring_cqe *cq;
// One full TLS record, the only memory kept between two calls from Blood.
// Longer frames take the slow path, one write per client.
static uint8_t packet[16384];
static size_t length;

static void *area(unsigned long offset, size_t len) {
    void *base = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, ringfd, offset);
    if (base == MAP_FAILED) {
        perror("mmap io_uring");
        abort();
    }
    return base;
}

int bs_setting(const char *key, int fallback, int lo, int hi) {
    const char *s = getenv(key);
    if (!s) return fallback;
    char *end;
    long v = strtol(s, &end, 10);
    if (!*s || *end || v < lo || v > hi) {
        fprintf(stderr, "invalid %s\n", key);
        exit(2);
    }
    return (int)v;
}

static struct Fast local_tls;
struct Fast *fast = &local_tls;

int ur_init(void) {
    int workers = bs_setting("BS_RING_SIZE", 1, 1, 16);
    if (getenv("BS_RING_ID") && getenv("BS_RING_SIZE")) {
        int i = bs_setting("BS_RING_ID", 0, 0, workers - 1);
        Counters *a = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, 3, STATS_AT);
        if (a == MAP_FAILED) return -1;
        stats = a + i;
        fast = (struct Fast *)((char *)a + 2048) + i;
    }
    const char *mode = getenv("BS_BACKEND");
    depth = bs_setting("BS_DEPTH", 256, 1, DEPTH);
    window = bs_setting("BS_WINDOW", 4, 1, MAX_WINDOW);
    limit = depth * window;
    if ((depth & (depth - 1)) || (window & (window - 1))) return -1;
    stats->depth = depth;
    if (mode && !strcmp(mode, "send")) return depth;
    int automatic = !mode || !strcmp(mode, "auto");
    sqpoll = mode && !strcmp(mode, "sqpoll");
    if (!sqpoll && !automatic && strcmp(mode, "uring")) return -1;
    fixed = bs_setting("BS_FIXED", 1, 0, 1);
    struct io_uring_params p = {0};
    p.flags = IORING_SETUP_SINGLE_ISSUER | (sqpoll ? IORING_SETUP_SQPOLL : IORING_SETUP_COOP_TASKRUN);
    if (sqpoll) p.sq_thread_idle = 2;
    ringfd = syscall(SYS_io_uring_setup, limit, &p);
    if (ringfd < 0) {
        perror("io_uring_setup");
        fixed = 0;
        return automatic ? (int)depth : -1;
    }
    if (p.sq_entries < limit || p.cq_entries < limit) return -1;
    if (fixed) {
        struct rlimit rl;
        if (getrlimit(RLIMIT_NOFILE, &rl)) return -1;
        nfiles = bs_setting("BS_FILES", 131072 / workers + 1024, 1, 1048576);
        if (rl.rlim_cur < nfiles) nfiles = (unsigned)rl.rlim_cur;
        struct io_uring_rsrc_register table = {.nr = nfiles, .flags = IORING_RSRC_REGISTER_SPARSE};
        if (syscall(SYS_io_uring_register, ringfd, IORING_REGISTER_FILES2, &table, sizeof table) < 0) {
            perror("register files");
            if (!automatic) return -1;
            fixed = 0;
        }
    }
    size_t slen = p.sq_off.array + p.sq_entries * sizeof(unsigned);
    size_t clen = p.cq_off.cqes + p.cq_entries * sizeof(*cq);
    int single = p.features & IORING_FEAT_SINGLE_MMAP;
    char *s = area(IORING_OFF_SQ_RING, single && clen > slen ? clen : slen);
    char *c = single ? s : area(IORING_OFF_CQ_RING, clen);
    sq = area(IORING_OFF_SQES, p.sq_entries * sizeof(*sq));
    shead = (unsigned *)(s + p.sq_off.head);
    stail = (unsigned *)(s + p.sq_off.tail);
    sflags = (unsigned *)(s + p.sq_off.flags);
    chead = (unsigned *)(c + p.cq_off.head);
    ctail = (unsigned *)(c + p.cq_off.tail);
    indices = (unsigned *)(s + p.sq_off.array);
    smask = *(unsigned *)(s + p.sq_off.ring_mask);
    cmask = *(unsigned *)(c + p.cq_off.ring_mask);
    cq = (struct io_uring_cqe *)(c + p.cq_off.cqes);
    for (unsigned i = 0; i < p.sq_entries; i++) {
        indices[i] = i;
        sq[i].opcode = IORING_OP_SEND;
        sq[i].flags = fixed ? IOSQE_FIXED_FILE : 0;
        sq[i].addr = (uintptr_t)packet;
        sq[i].msg_flags = MSG_NOSIGNAL | MSG_DONTWAIT;
    }
    stats->backend = 1;
    stats->sqpoll = sqpoll;
    return depth;
}

// A slot always has the same index as its live process fd. No close or reuse
// during a broadcast. Removing a reference must succeed before closing the fd.
static int change(int fd, int value) {
    if (length || outstanding) abort();
    if (!fixed) return 1;
    if ((unsigned)fd >= nfiles) {
        errno = EMFILE;
        return 0;
    }
    struct io_uring_files_update update = {.offset = fd, .fds = (uintptr_t)&value};
    long r;
    do r = syscall(SYS_io_uring_register, ringfd, IORING_REGISTER_FILES_UPDATE, &update, 1);
    while (r < 0 && errno == EINTR);
    return r == 1;
}

int32_t ur_attach(int32_t fd) {
    if (!change(fd, fd)) return 0;
    if (fixed) stats->attached++;
    return 1;
}

int32_t ur_detach(int32_t fd) {
    if (!change(fd, -1)) {
        perror("detach");
        abort();
    }
    if (fixed) stats->detached++;
    return 1;
}

int32_t bs_begin(const uint8_t *frame, size_t len) {
    if (length || outstanding || !len || len > sizeof packet) abort();
    memcpy(packet, frame, len);
    length = len;
    return 1;
}

static inline void record(int32_t *bad, unsigned *count, unsigned fd, int res) {
    if (res == (int)length) {
        stats->full++;
        return;
    }
    if (res == -EAGAIN || res == -EINTR || res > 0) {
        res = res > 0 ? res : 0;
        stats->pending++;
    } else {
        res = -1;
        stats->failed++;
    }
    bad[2 * (*count)] = fd;
    bad[2 * (*count) + 1] = res;
    ++*count;
}

static void enter_ring(unsigned n, unsigned min, unsigned flags) {
    stats->enters++;
    int r = syscall(SYS_io_uring_enter, ringfd, n, min, flags, NULL, 0);
    if (r < 0 && errno != EINTR) {
        perror("io_uring_enter");
        abort();
    }
}

// Drain only when the next batch would exceed the credit window, or at
// the event boundary. Decode completions by fd, never by submission order.
static unsigned reap(unsigned need, int32_t *bad) {
    unsigned count = 0;
    while (need) {
        unsigned head = __atomic_load_n(chead, __ATOMIC_RELAXED);
        unsigned avail = __atomic_load_n(ctail, __ATOMIC_ACQUIRE) - head;
        if (avail > outstanding) abort();
        if (avail < need) {
            stats->waits++;
            enter_ring(0, need, IORING_ENTER_GETEVENTS);
            continue;
        }
        for (unsigned j = 0; j < avail; j++) {
            struct io_uring_cqe *e = &cq[(head + j) & cmask];
            record(bad, &count, (unsigned)e->user_data, e->res);
        }
        __atomic_store_n(chead, head + avail, __ATOMIC_RELEASE);
        stats->completed += avail;
        outstanding -= avail;
        need = 0;
    }
    return count;
}

// The output contains pairs (fd, progress) for slow or failed sends only.
// Finishing an event always waits for every reference to packet to expire.
uint64_t bs_batch(const uint32_t *fds, size_t n, int32_t *bad, size_t cap) {
    if (!length || !n || n > depth || cap < limit * 2) abort();
    // Defense in depth: no raw send is permitted on a user-space TLS socket.
    for (size_t i = 0; i < n; i++)
        if (!bs_submit_allowed(fds[i])) abort();
    stats->batches++;
    if (ringfd < 0) {
        fast->direct += n;
        unsigned count = 0;
        for (unsigned i = 0; i < n; i++) {
            int r = send(fds[i], packet, length, MSG_NOSIGNAL | MSG_DONTWAIT);
            record(bad, &count, fds[i], r < 0 ? -errno : r);
        }
        return count;
    }
    fast->submitted += n;
    // Refill in groups instead of waking the issuer for every batch.
    unsigned need = outstanding + n > limit ? outstanding + (unsigned)n - limit : 0;
    if (need && window >= 4 && outstanding >= limit / 2) need = limit / 2;
    unsigned count = need ? reap(need, bad) : 0;
    unsigned start = __atomic_load_n(stail, __ATOMIC_RELAXED);
    // CQEs can become visible just before the kernel publishes its SQ head.
    while (start - __atomic_load_n(shead, __ATOMIC_ACQUIRE) + n > smask + 1) __builtin_ia32_pause();
    for (unsigned i = 0; i < n; i++) {
        struct io_uring_sqe *op = &sq[(start + i) & smask];
        op->fd = fds[i];
        op->len = length;
        op->user_data = fds[i];
    }
    __atomic_store_n(stail, start + (unsigned)n, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    // Conservative proof: after publishing the new tail, fewer CQEs exist
    // than sends previously outstanding, even counting any new completions.
    if (__atomic_load_n(ctail, __ATOMIC_ACQUIRE) - __atomic_load_n(chead, __ATOMIC_RELAXED) < outstanding)
        stats->overlap++;
    outstanding += n;
    if (outstanding > stats->peak) stats->peak = outstanding;
    if (fixed) stats->fixed_sends += n;
    if (sqpoll) {
        if (__atomic_load_n(sflags, __ATOMIC_ACQUIRE) & IORING_SQ_NEED_WAKEUP) {
            stats->wakes++;
            enter_ring(0, 0, IORING_ENTER_SQ_WAKEUP);
        }
    } else {
        unsigned tail = start + (unsigned)n;
        for (;;) {
            unsigned left = tail - __atomic_load_n(shead, __ATOMIC_ACQUIRE);
            if (!left) break;
            if (left > n) abort();
            enter_ring(left, 0, 0);
        }
    }
    return count;
}

uint64_t bs_finish(int32_t *bad, size_t cap) {
    if (!length || cap < 2 * limit) abort();
    unsigned count = reap(outstanding, bad);
    length = 0;
    return count;
}
