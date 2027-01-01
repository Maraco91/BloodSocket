// Shared by the C files of the server: the counters of the TLS profile and a few calls.
#pragma once
#include <stdint.h>

enum { MAXFD = 300000 };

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
int ip_init(void);
int ip_enter(int fd);
void ip_leave(int fd);
int metrics_init(void);
