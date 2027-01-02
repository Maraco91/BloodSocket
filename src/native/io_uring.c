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
static int ringfd = -1, ring_reg = -1, reg_for_reg, fixed, sqpoll, no_sqarray;
static unsigned *shead, *stail, *sflags, *chead, *ctail, *indices, smask, cmask;
static unsigned depth, window, limit, nfiles, outstanding;
static struct io_uring_sqe *sq;
static struct io_uring_cqe *cq;
// One full TLS record, page-aligned so small frames never straddle a page boundary.
// Longer frames take the slow path, one write per client.
static _Alignas(4096) uint8_t packet[16384];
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

static int setup_ring(struct io_uring_params *p, unsigned flags) {
    memset(p, 0, sizeof *p);
    p->flags = flags;
    if (sqpoll) p->sq_thread_idle = 2;
    return (int)syscall(SYS_io_uring_setup, limit, p);
}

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
    ringfd = -1;
    ring_reg = -1;
    reg_for_reg = 0;
    no_sqarray = 0;
    if (mode && !strcmp(mode, "send")) return depth;
    int automatic = !mode || !strcmp(mode, "auto");
    sqpoll = mode && !strcmp(mode, "sqpoll");
    if (!sqpoll && !automatic && strcmp(mode, "uring")) return -1;
    fixed = bs_setting("BS_FIXED", 1, 0, 1);

    // Keep COOP_TASKRUN (NOT DEFER_TASKRUN): DEFER_TASKRUN regresses real kTLS TCP fanout.
    unsigned base = IORING_SETUP_SINGLE_ISSUER | (sqpoll ? IORING_SETUP_SQPOLL : IORING_SETUP_COOP_TASKRUN);
    unsigned extra = 0;
#ifdef IORING_SETUP_SUBMIT_ALL
    extra |= IORING_SETUP_SUBMIT_ALL;
#endif
    struct io_uring_params p;
    ringfd = -1;
#ifdef IORING_SETUP_NO_SQARRAY
    ringfd = setup_ring(&p, base | extra | IORING_SETUP_NO_SQARRAY);
    if (ringfd >= 0) {
        no_sqarray = 1;
    } else if (errno == EINVAL || errno == EOPNOTSUPP)
#endif
    {
        if (extra) ringfd = setup_ring(&p, base | extra);
        if (ringfd < 0 && (!extra || errno == EINVAL || errno == EOPNOTSUPP))
            ringfd = setup_ring(&p, base);
    }
    if (ringfd < 0) {
        perror("io_uring_setup");
        fixed = 0;
        return automatic ? (int)depth : -1;
    }
    if (p.sq_entries < limit || p.cq_entries < limit) return -1;
#ifdef IORING_ENTER_REGISTERED_RING
    {
        struct io_uring_rsrc_update up = {.offset = (uint32_t)-1, .data = (uint64_t)ringfd};
        if (syscall(SYS_io_uring_register, ringfd, IORING_REGISTER_RING_FDS, &up, 1) == 1) {
            ring_reg = (int)up.offset;
#ifdef IORING_FEAT_REG_REG_RING
            reg_for_reg = (p.features & IORING_FEAT_REG_REG_RING) != 0;
#endif
        }
    }
#endif
    if (fixed) {
        struct rlimit rl;
        if (getrlimit(RLIMIT_NOFILE, &rl)) return -1;
        nfiles = bs_setting("BS_FILES", 131072 / workers + 1024, 1, 1048576);
        if (rl.rlim_cur < nfiles) nfiles = (unsigned)rl.rlim_cur;
        struct io_uring_rsrc_register table = {.nr = nfiles, .flags = IORING_RSRC_REGISTER_SPARSE};
        unsigned op = IORING_REGISTER_FILES2;
        int regfd = ringfd;
#ifdef IORING_FEAT_REG_REG_RING
        if (reg_for_reg) {
            op |= IORING_REGISTER_USE_REGISTERED_RING;
            regfd = ring_reg;
        }
#endif
        if (syscall(SYS_io_uring_register, regfd, op, &table, sizeof table) < 0) {
            perror("register files");
            if (!automatic) return -1;
            fixed = 0;
        }
    }
    size_t slen = no_sqarray ? (p.sq_off.flags + sizeof(unsigned)) : (p.sq_off.array + p.sq_entries * sizeof(unsigned));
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
    indices = no_sqarray ? NULL : (unsigned *)(s + p.sq_off.array);
    smask = *(unsigned *)(s + p.sq_off.ring_mask);
    cmask = *(unsigned *)(c + p.cq_off.ring_mask);
    cq = (struct io_uring_cqe *)(c + p.cq_off.cqes);
    for (unsigned i = 0; i < p.sq_entries; i++) {
        if (!no_sqarray) indices[i] = i;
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
    unsigned op = IORING_REGISTER_FILES_UPDATE;
    int regfd = ringfd;
#ifdef IORING_FEAT_REG_REG_RING
    if (reg_for_reg) {
        op |= IORING_REGISTER_USE_REGISTERED_RING;
        regfd = ring_reg;
    }
#endif
    long r;
    do r = syscall(SYS_io_uring_register, regfd, op, &update, 1);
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

__attribute__((noinline, cold)) static void record_slow(int32_t *bad, unsigned *count, unsigned fd, int res) {
    if (res == -EAGAIN || res == -EINTR || res > 0) {
        res = res > 0 ? res : 0;
        stats->pending++;
    } else {
        res = -1;
        stats->failed++;
    }
    unsigned idx = (*count)++;
    bad[2 * idx] = (int32_t)fd;
    bad[2 * idx + 1] = res;
}

static void enter_ring(unsigned n, unsigned min, unsigned flags) {
    stats->enters++;
    int fd = ringfd;
#ifdef IORING_ENTER_REGISTERED_RING
    if (ring_reg >= 0) {
        fd = ring_reg;
        flags |= IORING_ENTER_REGISTERED_RING;
    }
#endif
    int r = (int)syscall(SYS_io_uring_enter, fd, n, min, flags, NULL, 0);
    if (r < 0 && errno != EINTR) {
        perror("io_uring_enter");
        abort();
    }
}

// Drain only when the next batch would exceed the credit window, or at
// the event boundary. Decode completions by fd, never by submission order.
static unsigned reap(unsigned need, int32_t *bad) {
    unsigned count = 0;
    int expected = (int)length;
    struct io_uring_cqe *ring = cq;
    unsigned cap = cmask + 1;
    while (need) {
        unsigned head = __atomic_load_n(chead, __ATOMIC_RELAXED);
        unsigned avail = __atomic_load_n(ctail, __ATOMIC_ACQUIRE) - head;
        if (avail > outstanding) abort();
        if (avail < need) {
            stats->waits++;
            enter_ring(0, need, IORING_ENTER_GETEVENTS);
            continue;
        }
        unsigned full = 0;
        unsigned off = head & cmask;
        unsigned first = cap - off;
        if (first > avail) first = avail;
        for (unsigned j = 0; j < first; j++) {
            struct io_uring_cqe *e = &ring[off + j];
            if (__builtin_expect(e->res == expected, 1))
                full++;
            else
                record_slow(bad, &count, (unsigned)e->user_data, e->res);
        }
        unsigned rest = avail - first;
        for (unsigned j = 0; j < rest; j++) {
            struct io_uring_cqe *e = &ring[j];
            if (__builtin_expect(e->res == expected, 1))
                full++;
            else
                record_slow(bad, &count, (unsigned)e->user_data, e->res);
        }
        __atomic_store_n(chead, head + avail, __ATOMIC_RELEASE);
        stats->full += full;
        stats->completed += avail;
        outstanding -= avail;
        need = 0;
    }
    return count;
}

// The output contains pairs (fd, progress) for slow or failed sends only.
// Finishing an event always waits for every reference to packet to expire.
static uint64_t submit_batch(const uint32_t *fds, size_t n, int32_t *bad) {
    stats->batches++;
    if (ringfd < 0) {
        fast->direct += n;
        unsigned count = 0, full = 0;
        int expected = (int)length;
        for (unsigned i = 0; i < n; i++) {
            int r = (int)send(fds[i], packet, length, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (__builtin_expect(r == expected, 1))
                full++;
            else
                record_slow(bad, &count, fds[i], r < 0 ? -errno : r);
        }
        stats->full += full;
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
    unsigned off = start & smask;
    unsigned sqcap = smask + 1;
    unsigned first = sqcap - off;
    if (first > (unsigned)n) first = (unsigned)n;
    uint32_t pkt_len = (uint32_t)length;
    struct io_uring_sqe *sring = sq;
    for (unsigned i = 0; i < first; i++) {
        uint32_t fd = fds[i];
        struct io_uring_sqe *op = &sring[off + i];
        op->fd = (int32_t)fd;
        op->len = pkt_len;
        op->user_data = fd;
    }
    unsigned rest = (unsigned)n - first;
    for (unsigned i = 0; i < rest; i++) {
        uint32_t fd = fds[first + i];
        struct io_uring_sqe *op = &sring[i];
        op->fd = (int32_t)fd;
        op->len = pkt_len;
        op->user_data = fd;
    }
    unsigned tail = start + (unsigned)n;
    __atomic_store_n(stail, tail, __ATOMIC_RELEASE);
    if (sqpoll) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (__atomic_load_n(ctail, __ATOMIC_ACQUIRE) - __atomic_load_n(chead, __ATOMIC_RELAXED) < outstanding)
            stats->overlap++;
    }
    outstanding += (unsigned)n;
    if (outstanding > stats->peak) stats->peak = outstanding;
    if (fixed) stats->fixed_sends += n;
    if (sqpoll) {
        if (__atomic_load_n(sflags, __ATOMIC_ACQUIRE) & IORING_SQ_NEED_WAKEUP) {
            stats->wakes++;
            enter_ring(0, 0, IORING_ENTER_SQ_WAKEUP);
        }
    } else {
        for (;;) {
            unsigned left = tail - __atomic_load_n(shead, __ATOMIC_ACQUIRE);
            if (!left) break;
            if (left > n) abort();
            enter_ring(left, 0, 0);
        }
    }
    return count;
}

uint64_t bs_batch(const uint32_t *fds, size_t n, int32_t *bad, size_t cap) {
    if (!length || !n || n > depth || cap < limit * 2) abort();
    // Defense in depth: no raw send is permitted on a user-space TLS socket.
    for (size_t i = 0; i < n; i++)
        if (!bs_submit_allowed(fds[i])) abort();
    return submit_batch(fds, n, bad);
}

// Filters eligible kTLS sockets in one pass (single hot[fd] lookup) and submits
// them directly, returning ineligible fds in skipped[0..meta[1]].
uint64_t bs_send_batch(const uint32_t *fds, size_t n, uint32_t *skipped, size_t skip_cap, uint64_t *meta,
                       size_t meta_cap, int32_t *bad, size_t bad_cap) {
    if (!length || !n || n > depth || skip_cap < n || meta_cap < 2 || bad_cap < limit * 2) abort();
    uint32_t ok[DEPTH];
    size_t ok_n = 0, skip_n = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t fd = fds[i];
        if (__builtin_expect(bs_submit_allowed((int)fd), 1))
            ok[ok_n++] = fd;
        else
            skipped[skip_n++] = fd;
    }
    meta[0] = ok_n;
    meta[1] = skip_n;
    if (!ok_n) return 0;
    return submit_batch(ok, ok_n, bad);
}

uint64_t bs_finish(int32_t *bad, size_t cap) {
    if (!length || cap < 2 * limit) abort();
    unsigned count = reap(outstanding, bad);
    length = 0;
    return count;
}
