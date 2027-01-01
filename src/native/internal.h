// Shared by tls.c and io_uring.c: the counters of the TLS profile and a few calls.
#pragma once
#include <stdint.h>

struct Fast {
    uint64_t tx, rx, compact, submitted, fallback, direct, live, activated;
};

_Static_assert(sizeof(struct Fast) == 64, "TLS stats layout");
extern struct Fast *fast;
int32_t bs_eligible(int32_t fd);
int bs_submit_allowed(int fd);
int bs_setting(const char *key, int fallback, int lo, int hi);
int ur_init(void);
int32_t ur_attach(int32_t fd);
int32_t ur_detach(int32_t fd);
