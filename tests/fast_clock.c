// Loaded into the server by the `listener` test: its seconds pass 20 times as fast.
#include <time.h>

time_t time(time_t *out) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    time_t now = t.tv_sec * 20 + t.tv_nsec / 50000000;
    if (out) *out = now;
    return now;
}
