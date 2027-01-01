// Linux process supervisor. No HTTP, TLS, WebSocket or application traffic here.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include "shared_memory.h"

enum { POLL_MS = 100, STARTUP_S = 30, GRACE_S = 4 };

static volatile sig_atomic_t stopping;

static void stop(int sig) {
    (void)sig;
    stopping = 1;
}

static int number(const char *key, int fallback, int lo, int hi) {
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

// Reaps one worker: 1 found, 0 none yet, -1 no children. As PID 1 of a container
// the supervisor also inherits orphans, which must not count as workers.
static int reap(pid_t *kids, int n, int *status, int flags) {
    pid_t p;
    while ((p = waitpid(-1, status, flags)) > 0 || (p < 0 && errno == EINTR))
        for (int i = 0; i < n; i++)
            if (p > 0 && kids[i] == p) {
                kids[i] = 0;
                return 1;
            }
    return p;
}

int main(void) {
    int n = number("BS_WORKERS", 4, 1, 16);
    // Seconds without progress before the group is replaced. Idle workers wake up
    // every second. 0 turns the check off, for a debugger.
    int patience = number("BS_WATCHDOG", 5, 0, 3600);
    if (patience == 1) patience = 2;
    int fds[17];
    fds[0] = memfd_create("bloodsocket", MFD_CLOEXEC);
    if (fds[0] < 0 || ftruncate(fds[0], SHARED_BYTES)) return 2;
    char *page = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fds[0], STATS_AT);
    if (page == MAP_FAILED) return 2;
    struct Beat *beats = (struct Beat *)(page + BEATS_AT);
    for (int i = 1; i <= n; i++) fds[i] = eventfd(0, EFD_SEMAPHORE | EFD_NONBLOCK | EFD_CLOEXEC);
    for (int i = 0; i <= n; i++) {
        int fd = fcntl(fds[i], F_DUPFD_CLOEXEC, 32);
        if (fd < 0) return 2;
        close(fds[i]);
        fds[i] = fd;
    }
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    pid_t kids[16] = {0}, parent = getpid();
    char count[16];
    snprintf(count, sizeof count, "%d", n);
    if (setenv("BS_RING_SIZE", count, 1)) return 2;
    int launched = 0;
    for (int i = 0; i < n && !stopping; i++) {
        pid_t pid = fork();
        if (pid < 0) break;
        if (pid == 0) {
            signal(SIGTERM, SIG_DFL);
            signal(SIGINT, SIG_DFL);
            // SIGKILL: a frozen orphan would keep its share of the port.
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(2);
            for (int j = 0; j <= n; j++)
                if (dup2(fds[j], j + 3) < 0) _exit(2);
            char id[16];
            snprintf(id, sizeof id, "%d", i);
            if (setenv("BS_RING_ID", id, 1)) _exit(2);
            execl("./bloodsocket", "bloodsocket", NULL);
            perror("exec bloodsocket");
            _exit(2);
        }
        kids[launched++] = pid;
    }
    for (int i = 0; i <= n; i++) close(fds[i]);
    int left = launched;
    if (launched == n) {
        puts("STARTED BloodSocket 0.1.1");
        fflush(stdout);
        uint64_t seen[16] = {0};
        int still[16] = {0}; // polls without progress, not clock time: a paused VM adds none
        int stuck = 0;
        while (!stopping && !stuck) {
            int status;
            int gone = reap(kids, launched, &status, WNOHANG);
            if (gone > 0) {
                left--;
                fprintf(stderr, "Worker stopped (%d), shutting down group\n", status);
                break;
            }
            if (gone < 0) break;
            usleep(POLL_MS * 1000);
            for (int i = 0; i < n && patience; i++) {
                uint64_t now = atomic_load_explicit(&beats[i].value, memory_order_relaxed);
                int seconds = now || patience > STARTUP_S ? patience : STARTUP_S;
                if (now != seen[i]) {
                    seen[i] = now;
                    still[i] = 0;
                } else if (++still[i] >= seconds * 1000 / POLL_MS) {
                    fprintf(stderr, "Worker %d (pid %d) made no progress for %d s, shutting down group\n", i,
                            (int)kids[i], seconds);
                    stuck = 1;
                    break;
                }
            }
        }
    }
    // On request the workers say goodbye to their clients. After a failure every
    // moment counts, and the state of the others is not complete anyway.
    for (int i = 0; i < launched; i++)
        if (kids[i]) kill(kids[i], stopping ? SIGTERM : SIGKILL);
    // A stopped or stuck worker never acts on SIGTERM. Do not wait for it forever.
    for (int t = 0; left > 0 && t < GRACE_S * 20; t++) {
        while (reap(kids, launched, NULL, WNOHANG) > 0) left--;
        if (left > 0) usleep(50000);
    }
    for (int i = 0; i < launched; i++)
        if (kids[i]) kill(kids[i], SIGKILL);
    while (left > 0 && reap(kids, launched, NULL, 0) > 0) left--;
    return stopping ? 0 : 1;
}
