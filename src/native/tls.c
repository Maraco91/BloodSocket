// Linux, OpenSSL 3. One nonblocking TLS context per worker. No protocol parsing here.
#include "internal.h"
#include "shared_memory.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <linux/tls.h>
#include <errno.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/core_names.h>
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
#ifdef __GLIBC__
#include <malloc.h>
#endif

// AES-GCM protects about 2^24.5 full records with one key (RFC 8446, 5.5) and
// kTLS sockets never update theirs. Each one gets its own allowance between
// RECORDS and twice that, so clients that joined together do not leave together.
// SPARE lets the last messages and the close frame out: 2^24+2^22 at most.
enum { RECORDS = 1 << 23, SPARE = 1 << 22 };

static SSL_CTX *ctx;
static int require_tx, use_ktls, depth, compact, allowance;

enum { S_DONE = 1, S_TX = 2, S_RX = 4, S_BLOCKED = 8, S_DEAD = 16, S_COMPACT = 32 };

struct HotSession {
    int32_t left; // records before this key is worn, kTLS TX only
    uint8_t flags;
    uint8_t _pad[3];
};
_Static_assert(sizeof(struct HotSession) == 8, "hot session layout");

static struct HotSession hot[MAXFD];
static SSL *ssl_tab[MAXFD];
#ifdef __GLIBC__
static uint64_t ssl_freed, ssl_trimmed;
#endif

static const char *secret, *cert, *key;
static size_t secret_len;
static EVP_MAC *hmac_mac;
static EVP_MAC_CTX *hmac_ctx;
static EVP_MD *md5_alg;
static EVP_MD_CTX *md5_ctx;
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
    enum { RAND_POOL = 512 };
    static uint64_t pool[RAND_POOL];
    static unsigned pos = RAND_POOL;
    if (pos == RAND_POOL) {
        if (RAND_bytes((unsigned char *)pool, sizeof pool) != 1) abort();
        pos = 0;
    }
    uint64_t n = pool[pos];
    pool[pos++] = 0;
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
        !SSL_CTX_set_ciphersuites(c, "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256") ||
        SSL_CTX_use_certificate_chain_file(c, cert) != 1 ||
        SSL_CTX_use_PrivateKey_file(c, key, SSL_FILETYPE_PEM) != 1 || SSL_CTX_check_private_key(c) != 1) {
        SSL_CTX_free(c);
        return NULL;
    }
    SSL_CTX_set_mode(c, SSL_MODE_RELEASE_BUFFERS | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    SSL_CTX_set_options(c, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION | SSL_OP_CIPHER_SERVER_PREFERENCE);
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
    secret_len = secret ? strlen(secret) : 0;
    if (!secret || secret_len < 32 || !key || !cert || !bs_port()) return -1;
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
    hmac_mac = EVP_MAC_fetch(NULL, "HMAC", NULL);
    hmac_ctx = hmac_mac ? EVP_MAC_CTX_new(hmac_mac) : NULL;
    OSSL_PARAM hmac_params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, "SHA256", 0),
        OSSL_PARAM_construct_end(),
    };
    if (!hmac_ctx || !EVP_MAC_init(hmac_ctx, (const unsigned char *)secret, secret_len, hmac_params)) return -1;
    md5_alg = EVP_MD_fetch(NULL, "MD5", NULL);
    md5_ctx = EVP_MD_CTX_new();
    if (!md5_alg || !md5_ctx || !EVP_DigestInit_ex2(md5_ctx, md5_alg, NULL)) return -1;
    return timer;
}

int32_t bs_tick(void) {
    uint64_t n;
    bs_beat();
    if (read(timer, &n, 8) != 8) return 0;
    renew();
#ifdef __GLIBC__
    if (ssl_freed - ssl_trimmed >= 1024) {
        malloc_trim(0);
        ssl_trimmed = ssl_freed;
    }
#endif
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
static int nodelay_inherited;

// Set TCP_NODELAY once on the listening socket so Linux inherits it on every accept().
int32_t bs_nodelay(int32_t listener) {
    int on = 1;
    if (setsockopt(listener, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0) nodelay_inherited = 1;
    return nodelay_inherited;
}

int32_t bs_shut(int32_t listener) { return shutdown(listener, SHUT_RD); }

uint64_t bs_depth(void) { return depth; }

// 1 when done, -1 when its IP address has too many connections, 0 for anything else.
int32_t bs_attach(int fd) {
    if (fd < 0 || fd >= MAXFD || (hot[fd].flags & S_DONE) || ssl_tab[fd]) return 0;
    if (!ip_enter(fd)) return -1;
    if (!nodelay_inherited) {
        int on = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    }

    SSL *s = SSL_new(ctx);
    if (!s || SSL_set_fd(s, fd) != 1) {
        if (s) {
            SSL_free(s);
#ifdef __GLIBC__
            ssl_freed++;
#endif
        }
        ERR_clear_error();
        ip_leave(fd);
        return 0;
    }
    SSL_set_accept_state(s);
    ssl_tab[fd] = s;
    return 1;
}

static int activate(int fd) {
    struct HotSession *p = &hot[fd];
    SSL *s = ssl_tab[fd];
    int tx = BIO_get_ktls_send(SSL_get_wbio(s));
    int rx = BIO_get_ktls_recv(SSL_get_rbio(s));
    if (require_tx && !tx) {
        fputs("kTLS TX unavailable\n", stderr);
        return 0;
    }
    if (!use_ktls) tx = rx = 0;
    if (tx && !ur_attach(fd)) return 0;
    p->flags = (uint8_t)(S_DONE | (tx ? S_TX : 0) | (rx ? S_RX : 0));
    p->left = allowance + (int32_t)(bs_random() % (uint64_t)allowance);
    fast->tx += tx;
    fast->rx += rx;
    fast->activated += tx;
    fast->live++;

    return 1;
}

int32_t bs_eligible(int32_t fd) {
    if ((unsigned)fd >= MAXFD) return 0;
    const struct HotSession *p = &hot[fd];
    return (p->flags & (S_TX | S_BLOCKED)) == S_TX && p->left > 0;
}

int bs_submit_allowed(int fd) {
    if ((unsigned)fd >= MAXFD) return 0;
    struct HotSession *p = &hot[fd];
    if ((p->flags & (S_TX | S_BLOCKED)) != S_TX || p->left <= 0) return 0;
    p->left--;
    static uint32_t beat_div;
    if ((++beat_div & 63u) == 0) bs_beat();
    return 1;
}

int32_t bs_worn(int32_t fd) {
    const struct HotSession *p = &hot[fd];
    return (p->flags & S_TX) && p->left <= 0;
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
    struct HotSession *p = &hot[fd];
    SSL *s = ssl_tab[fd];
    if (!compact || !s || (p->flags & (S_TX | S_RX | S_BLOCKED)) != (S_TX | S_RX) ||
        SSL_version(s) != TLS1_3_VERSION || !SSL_is_init_finished(s) || SSL_has_pending(s) ||
        BIO_ctrl_pending(SSL_get_rbio(s)) || BIO_ctrl_wpending(SSL_get_wbio(s)))
        return 0;
    // SSL_set_fd uses a non-owning socket BIO. Linux retains the TLS record layer.
    SSL_set_quiet_shutdown(s, 1);
    SSL_free(s);
#ifdef __GLIBC__
    ssl_freed++;
#endif
    ssl_tab[fd] = NULL;
    p->flags |= S_COMPACT;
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
    struct HotSession *p = &hot[fd];
    uint8_t f = p->flags;
    SSL *s = (f & S_COMPACT) ? NULL : ssl_tab[fd];
    ip_leave(fd);
    if (f & S_DONE) {
        if ((f & S_TX) && !ur_detach(fd)) abort();
        fast->tx -= (f & S_TX) != 0;
        fast->rx -= (f & S_RX) != 0;
        fast->live--;
        if (f & S_COMPACT) {
            if (!(f & S_DEAD)) notify_close(fd);
            fast->compact--;
        } else if (s) {
            if (f & S_DEAD)
                SSL_set_quiet_shutdown(s, 1);
            else if (SSL_shutdown(s) < 0)
                ERR_clear_error();
        }
    }
    if (s) {
        SSL_free(s);
#ifdef __GLIBC__
        ssl_freed++;
#endif
        ssl_tab[fd] = NULL;
    }
    *p = (struct HotSession){0};
    return 1;
}

static int kernel_read(int fd, struct HotSession *p, unsigned char *out, size_t cap) {
    struct iovec iov = {.iov_base = out, .iov_len = cap};

    union {
        struct cmsghdr align;
        unsigned char buf[CMSG_SPACE(1)];
    } control = {0};
    struct msghdr m = {
        .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control.buf, .msg_controllen = sizeof control.buf};
    int n = recvmsg(fd, &m, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    if (n <= 0) {
        p->flags |= S_DEAD;
        return -1;
    }
    if (m.msg_flags & (MSG_CTRUNC | MSG_TRUNC)) return -1;
    // Alerts and post-handshake records, including KeyUpdate, require reconnect.
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level == SOL_TLS && c->cmsg_type == TLS_GET_RECORD_TYPE &&
            (c->cmsg_len < CMSG_LEN(1) || *CMSG_DATA(c) != 23))
            return -1;
    }
    return n;
}

int32_t bs_read(int fd, unsigned char *out, size_t cap) {
    struct HotSession *p = &hot[fd];
    if (p->flags & S_COMPACT) return kernel_read(fd, p, out, cap);
    SSL *s = ssl_tab[fd];
    if (!s) return -1;
    p->flags &= (uint8_t)~S_BLOCKED;
    int n = SSL_read(s, out, (int)cap);
    if (n > 0) {
        if (!(p->flags & S_DONE) && !activate(fd)) return -1;
        return n;
    }
    int err = SSL_get_error(s, n);
    if (err == SSL_ERROR_WANT_READ) return 0;
    if (err == SSL_ERROR_WANT_WRITE) {
        p->flags |= S_BLOCKED;
        return -2;
    }
    if (err == SSL_ERROR_SYSCALL || err == SSL_ERROR_SSL) p->flags |= S_DEAD;
    ERR_clear_error();
    return -1;
}

// Record bytes held by OpenSSL. Compact sockets keep everything in the kernel.
int32_t bs_buffered(int fd) {
    if (hot[fd].flags & S_COMPACT) return 0;
    SSL *s = ssl_tab[fd];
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
    struct HotSession *p = &hot[fd];
    if ((p->flags & S_TX) && p->left <= -SPARE) return -1;
    if (p->flags & S_COMPACT) {
        int n = send(fd, buf, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
        if (n > 0) {
            p->left -= (n + 16383) / 16384;
            return n;
        }
        p->flags |= S_DEAD;
        return -1;
    }
    SSL *s = ssl_tab[fd];
    if (!s) return -1;
    int n = SSL_write(s, buf, (int)len);
    if (n > 0) {
        if (p->flags & S_TX) p->left -= (n + 16383) / 16384;
        return n;
    }
    int err = SSL_get_error(s, n);
    if (err == SSL_ERROR_WANT_WRITE) return 0;
    if (err == SSL_ERROR_SYSCALL || err == SSL_ERROR_SSL) p->flags |= S_DEAD;
    ERR_clear_error();
    return -1;
}

int32_t bs_fallback(int fd, const unsigned char *buf, size_t len) {
    fast->fallback++;
    static uint32_t beat_div;
    if ((++beat_div & 63u) == 0) bs_beat();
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
    size_t size = 0;
    if (n != 64) return 0;
    if (!EVP_MAC_init(hmac_ctx, (const unsigned char *)secret, secret_len, NULL) ||
        (len && !EVP_MAC_update(hmac_ctx, src, len)) ||
        !EVP_MAC_final(hmac_ctx, mac, &size, sizeof mac) || size != 32) {
        ERR_clear_error();
        return 0;
    }
    hex(out, mac, 32);
    return CRYPTO_memcmp(out, proof, 64) == 0;
}

int32_t bs_checksum(const unsigned char *src, size_t len, const unsigned char *proof, size_t n) {
    // Pusher HTTP body checksum, authenticated separately with HMAC-SHA256.
    unsigned char digest[EVP_MAX_MD_SIZE], out[32];
    unsigned size = 0;
    if (n != 32) return 0;
    if (!EVP_DigestInit_ex2(md5_ctx, NULL, NULL) || (len && !EVP_DigestUpdate(md5_ctx, src, len)) ||
        !EVP_DigestFinal_ex(md5_ctx, digest, &size) || size != 16) {
        ERR_clear_error();
        return 0;
    }
    hex(out, digest, 16);
    return CRYPTO_memcmp(out, proof, 32) == 0;
}
