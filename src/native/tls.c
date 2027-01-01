// Linux, OpenSSL 3. One nonblocking TLS context per worker. No protocol parsing here.
#include "internal.h"
#include "shared_memory.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <linux/tls.h>
#include <errno.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <signal.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

// AES-GCM protects about 2^24.5 full records with one key (RFC 8446, 5.5) and
// kTLS sockets never update theirs. Each one gets its own allowance between
// RECORDS and twice that, so clients that joined together do not leave together.
// SPARE lets the last messages and the close frame out: 2^24+2^22 at most.
enum { RECORDS = 1 << 23, SPARE = 1 << 22 };

static SSL_CTX *ctx;
static int require_tx, use_ktls, depth, compact, allowance;

static struct Session {
    SSL *ssl;
    int32_t left; // records before this key is worn, kTLS TX only
    unsigned char done, tx, rx, blocked;
} sessions[MAXFD];

static const char *secret, *cert, *key;
static int timer;

// Differs after either file is written, replaced or given other permissions.
static struct Files {
    struct timespec changed[2];
    ino_t inode[2];
} seen;

uint16_t bs_port(void) {
    const char *s = getenv("BS_PORT");
    return s ? (uint16_t)atoi(s) : 8443;
}

uint64_t bs_time(void) { return time(NULL); }

uint64_t bs_millis(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

uint64_t bs_random(void) {
    uint64_t n;
    if (RAND_bytes((unsigned char *)&n, sizeof n) != 1) abort();
    return n;
}

static struct Files look(void) {
    const char *paths[2] = {cert, key};
    struct Files f = {0};
    for (int i = 0; i < 2; i++) {
        struct stat s;
        if (stat(paths[i], &s)) continue;
        f.changed[i] = s.st_ctim;
        f.inode[i] = s.st_ino;
    }
    return f;
}

static SSL_CTX *load(void) {
    SSL_CTX *c = SSL_CTX_new(TLS_server_method());
    if (!c || !SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION) ||
        SSL_CTX_use_certificate_chain_file(c, cert) != 1 ||
        SSL_CTX_use_PrivateKey_file(c, key, SSL_FILETYPE_PEM) != 1 || SSL_CTX_check_private_key(c) != 1) {
        SSL_CTX_free(c);
        return NULL;
    }
    SSL_CTX_set_mode(c, SSL_MODE_RELEASE_BUFFERS | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    SSL_CTX_set_options(c, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);
    SSL_CTX_set_session_cache_mode(c, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(c, 0);
    if (use_ktls) SSL_CTX_set_options(c, SSL_OP_ENABLE_KTLS);
    return c;
}

// Once a second: new connections get the certificate that is on disk now. A renewal
// writes two files, so wait until they stay the same. If they cannot be used, keep
// the old ones and try again every minute. Open connections keep their own context.
static void renew(void) {
    static int wait, failed;
    struct Files now = look();
    if (memcmp(&now, &seen, sizeof now)) {
        seen = now;
        wait = 2;
        failed = 0;
        return;
    }
    if (!wait || --wait) return;
    int speaks = bs_setting("BS_RING_ID", 0, 0, 15) == 0; // one line, not one per worker
    ERR_clear_error();
    SSL_CTX *fresh = load();
    if (fresh) {
        SSL_CTX_free(ctx);
        ctx = fresh;
        if (speaks) fputs("certificate renewed\n", stderr);
        return;
    }
    if (speaks && !failed) {
        fputs("new certificate refused, still using the old one\n", stderr);
        ERR_print_errors_fp(stderr);
    }
    ERR_clear_error();
    failed = 1;
    wait = 60;
}

int32_t bs_init(void) {
    signal(SIGPIPE, SIG_IGN);
    secret = getenv("BS_APP_SECRET");
    cert = getenv("BS_TLS_CERT");
    key = getenv("BS_TLS_KEY");
    if (!secret || strlen(secret) < 32 || !key || !cert || !bs_port()) return -1;
    const char *offload = getenv("BS_KTLS");
    compact = getenv("BS_COMPACT") && !strcmp(getenv("BS_COMPACT"), "1");
    use_ktls = !offload || strcmp(offload, "off");
    require_tx = offload && !strcmp(offload, "required");
    if (use_ktls && offload && !require_tx && strcmp(offload, "auto")) return -1;
    allowance = bs_setting("BS_RECORDS", RECORDS, 1000, RECORDS);

    seen = look();
    ctx = load();
    if (!ctx) {
        ERR_print_errors_fp(stderr);
        return -1;
    }
    depth = ur_init();
    if (depth <= 0 || !ip_init() || !metrics_init()) return -1;
    timer = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    struct itimerspec ts = {{1, 0}, {1, 0}};
    if (timer < 0 || timerfd_settime(timer, 0, &ts, NULL)) return -1;
    return timer;
}

int32_t bs_tick(void) {
    uint64_t n;
    bs_beat();
    if (read(timer, &n, 8) != 8) return 0;
    renew();
    return 1;
}

// Becomes readable when the launcher, systemd or Ctrl-C asks to stop.
int32_t bs_stop(void) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    return sigprocmask(SIG_BLOCK, &set, NULL) ? -1 : signalfd(-1, &set, SFD_CLOEXEC);
}

// Refuses new connections from now on. The open ones stay.
int32_t bs_shut(int32_t listener) { return shutdown(listener, SHUT_RD); }

uint64_t bs_depth(void) { return depth; }

// 1 when done, -1 when its IP address has too many connections, 0 for anything else.
int32_t bs_attach(int fd) {
    if (fd < 0 || fd >= MAXFD || sessions[fd].done || sessions[fd].ssl) return 0;
    if (!ip_enter(fd)) return -1;
    int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);

    SSL *s = SSL_new(ctx);
    if (!s || SSL_set_fd(s, fd) != 1) {
        SSL_free(s);
        ip_leave(fd);
        return 0;
    }
    SSL_set_accept_state(s);
    sessions[fd].ssl = s;
    return 1;
}

static int activate(int fd) {
    struct Session *p = &sessions[fd];
    int tx = BIO_get_ktls_send(SSL_get_wbio(p->ssl));
    int rx = BIO_get_ktls_recv(SSL_get_rbio(p->ssl));
    if (require_tx && !tx) {
        fputs("kTLS TX unavailable\n", stderr);
        return 0;
    }
    if (!use_ktls) tx = rx = 0;
    if (tx && !ur_attach(fd)) return 0;
    p->tx = tx;
    p->rx = rx;
    p->done = 1;
    p->left = allowance + (int32_t)(bs_random() % (uint64_t)allowance);
    fast->tx += tx;
    fast->rx += rx;
    fast->activated += tx;
    fast->live++;

    return 1;
}

int32_t bs_eligible(int32_t fd) {
    if ((unsigned)fd >= MAXFD) return 0;
    const struct Session *p = &sessions[fd];
    return p->tx && !p->blocked && p->left > 0;
}

int bs_submit_allowed(int fd) {
    if (!bs_eligible(fd)) return 0;
    sessions[fd].left--;
    bs_beat();
    return 1;
}

int32_t bs_worn(int32_t fd) {
    const struct Session *p = &sessions[fd];
    return p->tx && p->left <= 0;
}

// Unfinished connections allowed in this worker: its share of the total.
uint64_t bs_pending(void) {
    int n = bs_setting("BS_PENDING", 8192, 16, 1000000) / bs_setting("BS_RING_SIZE", 1, 1, 16);
    return n < 16 ? 16 : n;
}

// Seconds without a word from a client before it is disconnected.
uint64_t bs_silence(void) { return bs_setting("BS_SILENCE", 90, 30, 3600); }

// Optional short-lived TLS 1.3 data sockets only. Both offload directions
// must be active. Keep OpenSSL for HTTPS, partial offload and pending bytes.
int32_t bs_compact(int fd) {
    struct Session *p = &sessions[fd];
    SSL *s = p->ssl;
    if (!compact || !s || !p->tx || !p->rx || p->blocked || SSL_version(s) != TLS1_3_VERSION ||
        !SSL_is_init_finished(s) || SSL_has_pending(s) || BIO_ctrl_pending(SSL_get_rbio(s)) ||
        BIO_ctrl_wpending(SSL_get_wbio(s)))
        return 0;
    // SSL_set_fd uses a non-owning socket BIO. Linux retains the TLS record layer.
    SSL_set_quiet_shutdown(s, 1);
    SSL_free(s);
    p->ssl = NULL;
    fast->compact++;
    return 1;
}

static void notify_close(int fd) {
    unsigned char alert[2] = {1, 0};
    struct iovec iov = {.iov_base = alert, .iov_len = sizeof alert};

    union {
        struct cmsghdr align;
        unsigned char buf[CMSG_SPACE(1)];
    } control = {0};
    struct msghdr m = {
        .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control.buf, .msg_controllen = sizeof control.buf};
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level = SOL_TLS;
    c->cmsg_type = TLS_SET_RECORD_TYPE;
    c->cmsg_len = CMSG_LEN(1);
    *CMSG_DATA(c) = 21;
    (void)sendmsg(fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL);
}

int32_t bs_detach(int fd) {
    struct Session *p = &sessions[fd];
    ip_leave(fd);
    if (p->done) {
        if (p->tx && !ur_detach(fd)) abort();
        fast->tx -= p->tx;
        fast->rx -= p->rx;
        fast->live--;
        if (!p->ssl) {
            notify_close(fd);
            fast->compact--;
        } else
            SSL_shutdown(p->ssl);
    }
    SSL_free(p->ssl);
    *p = (struct Session){0};
    return 1;
}

static int kernel_read(int fd, unsigned char *out, size_t cap) {
    struct iovec iov = {.iov_base = out, .iov_len = cap};

    union {
        struct cmsghdr align;
        unsigned char buf[CMSG_SPACE(1)];
    } control = {0};
    struct msghdr m = {
        .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control.buf, .msg_controllen = sizeof control.buf};
    int n = recvmsg(fd, &m, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    if (n <= 0 || (m.msg_flags & (MSG_CTRUNC | MSG_TRUNC))) return -1;
    // Alerts and post-handshake records, including KeyUpdate, require reconnect.
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level == SOL_TLS && c->cmsg_type == TLS_GET_RECORD_TYPE &&
            (c->cmsg_len < CMSG_LEN(1) || *CMSG_DATA(c) != 23))
            return -1;
    }
    return n;
}

int32_t bs_read(int fd, unsigned char *out, size_t cap) {
    struct Session *p = &sessions[fd];
    if (!p->ssl) return p->done && p->rx ? kernel_read(fd, out, cap) : -1;
    p->blocked = 0;
    SSL *s = p->ssl;
    ERR_clear_error();
    int n = SSL_read(s, out, (int)cap);
    if (n > 0) {
        if (!p->done && !activate(fd)) return -1;
        return n;
    }
    int err = SSL_get_error(s, n);
    p->blocked = err == SSL_ERROR_WANT_WRITE;
    return err == SSL_ERROR_WANT_READ ? 0 : p->blocked ? -2 : -1;
}

// Record bytes held by OpenSSL. Compact sockets keep everything in the kernel.
int32_t bs_buffered(int fd) {
    SSL *s = sessions[fd].ssl;
    return s && SSL_has_pending(s);
}

int32_t bs_crowded(int32_t full) {
    static time_t last[2];
    time_t now = time(NULL);
    if (now - last[!!full] >= 60) {
        last[!!full] = now;
        fputs(full ? "accept paused: too many unfinished connections, see BS_PENDING\n"
                   : "accept paused: no free descriptors, raise ulimit -n\n",
              stderr);
    }
    return 1;
}

int32_t bs_write(int fd, const unsigned char *buf, size_t len) {
    struct Session *p = &sessions[fd];
    if (p->tx && p->left <= -SPARE) return -1;
    if (!p->ssl) {
        if (!p->done || !p->tx) return -1;
        int n = send(fd, buf, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
        if (n > 0) p->left -= (n + 16383) / 16384;
        return n > 0 ? n : -1;
    }
    SSL *s = p->ssl;
    ERR_clear_error();
    int n = SSL_write(s, buf, (int)len);
    if (n > 0) {
        if (p->tx) p->left -= (n + 16383) / 16384;
        return n;
    }
    return SSL_get_error(s, n) == SSL_ERROR_WANT_WRITE ? 0 : -1;
}

int32_t bs_fallback(int fd, const unsigned char *buf, size_t len) {
    fast->fallback++;
    bs_beat();
    return bs_write(fd, buf, len);
}

static void hex(unsigned char *out, const unsigned char *p, int n) {
    const char *digits = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
        out[i * 2] = digits[p[i] >> 4];
        out[i * 2 + 1] = digits[p[i] & 15];
    }
}

int32_t bs_check(const unsigned char *src, size_t len, const unsigned char *proof, size_t n) {
    unsigned char mac[32], out[64];
    unsigned size = 0;
    if (n != 64 || !HMAC(EVP_sha256(), secret, strlen(secret), src, len, mac, &size) || size != 32) return 0;
    hex(out, mac, 32);
    return CRYPTO_memcmp(out, proof, 64) == 0;
}

int32_t bs_checksum(const unsigned char *src, size_t len, const unsigned char *proof, size_t n) {
    // Pusher HTTP body checksum, authenticated separately with HMAC-SHA256.
    unsigned char digest[EVP_MAX_MD_SIZE], out[32];
    unsigned size = 0;
    if (n != 32 || !EVP_Digest(src, len, digest, &size, EVP_md5(), NULL) || size != 16) return 0;
    hex(out, digest, 16);
    return CRYPTO_memcmp(out, proof, 32) == 0;
}
