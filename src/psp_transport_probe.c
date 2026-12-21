/* Validation-only attribution of the transport's curl calls: the fetch
   probes of each multi call (tf_probe_fetch_multi_begin and _end) open a
   window, and linker interposition times the libc, firmware and mbed TLS
   primitives called inside it. No shipping dependency, allocation,
   socket-mode change, or change to curl's scheduling/ownership model. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <pspkernel.h>
#include <pspnet_inet.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include "tilefinch/psp_log.h"

enum { PROBE_DNS, PROBE_CONNECT, PROBE_SELECT, PROBE_RECV, PROBE_SEND,
       PROBE_SEMA, PROBE_DELAY, PROBE_NET_SELECT, PROBE_CLOSE, PROBE_COUNT };
static const char *const probe_names[PROBE_COUNT] = {
    "dns", "connect", "select", "recv", "send", "sema", "delay", "net-select",
    "close" };
/* The primitive the transport thread is inside right now, readable from the
   browser thread: a worker blocked in one firmware call never returns to be
   timed, so only a breadcrumb set before the call can name it. */
static volatile int probe_inflight_kind = -1;
static volatile int probe_inflight_fd;
static volatile uint64_t probe_inflight_start;
typedef struct { unsigned calls; uint64_t total, maximum; int fd; } ProbeCall;
static atomic_int probe_owner = ATOMIC_VAR_INIT(-1);
static ProbeCall probe_calls[PROBE_COUNT];
static unsigned probe_nonblock_checks, probe_nonblock_bad, probe_nonblock_unreadable;
static uint64_t probe_select_zero_max;

static uint64_t probe_now(void) { return sceKernelGetSystemTimeWide(); }
static bool probe_active(void)
{
    int owner = atomic_load_explicit(&probe_owner, memory_order_relaxed);
    return owner >= 0 && owner == sceKernelGetThreadId();
}
static void probe_record(unsigned kind, uint64_t start, int fd)
{
    ProbeCall *entry = &probe_calls[kind];
    uint64_t elapsed = probe_now() - start;
    entry->calls++;
    entry->total += elapsed;
    if (elapsed > entry->maximum) { entry->maximum = elapsed; entry->fd = fd; }
}
static bool probe_cpu(int thread, uint64_t *clocks, SceKernelThreadRunStatus *status)
{
    memset(status, 0, sizeof(*status));
    status->size = sizeof(*status);
    if (sceKernelReferThreadRunStatus(thread, status) < 0) return false;
    *clocks = ((uint64_t) status->runClocks.hi << 32) | status->runClocks.low;
    return true;
}

/* The window's start, kept for its end: only the thread that owns the
   window reads or writes these. */
static uint64_t probe_window_start, probe_window_cpu;
static bool probe_window_cpu_valid;
static SceKernelThreadRunStatus probe_window_status;

/* The fetch transport's probes (src/fetch/fetch_probes.h), which bracket
   each curl_multi_perform and curl_multi_poll. curl is built as LTO
   objects, so the linker cannot wrap those two: a call to a function
   defined in an LTO object is bound before --wrap applies. A nested or
   concurrent multi call opens no window and is not instrumented. */
void tf_probe_fetch_multi_begin(bool *window);
void tf_probe_fetch_multi_end(bool window, bool poll);

void tf_probe_fetch_multi_begin(bool *window)
{
    int thread = sceKernelGetThreadId(), expected = -1;
    *window = atomic_compare_exchange_strong(&probe_owner, &expected, thread);
    if (!*window) return;
    int saved_errno = errno;
    memset(probe_calls, 0, sizeof(probe_calls));
    probe_nonblock_checks = probe_nonblock_bad = probe_nonblock_unreadable = 0;
    probe_select_zero_max = 0;
    probe_window_cpu = 0;
    probe_window_cpu_valid = probe_cpu(thread, &probe_window_cpu,
                                       &probe_window_status);
    errno = saved_errno;
    probe_window_start = probe_now();
}

void tf_probe_fetch_multi_end(bool window, bool poll)
{
    if (!window) return;
    int saved_errno = errno;
    uint64_t elapsed = probe_now() - probe_window_start;
    uint64_t before_cpu = probe_window_cpu, after_cpu = 0;
    SceKernelThreadRunStatus before = probe_window_status, after;
    bool cpu_valid = probe_cpu(sceKernelGetThreadId(), &after_cpu, &after)
        && probe_window_cpu_valid && after_cpu >= before_cpu;
    ProbeCall calls[PROBE_COUNT];
    memcpy(calls, probe_calls, sizeof(calls));
    /* Only this thread accesses records until logging ends. */
    if (elapsed >= 100000 || probe_nonblock_checks) {
        psp_log_printf("tilefinch-transport-call: wall=%lluus cpu=%lluus cpu-valid=%u "
            "nonblock=%u bad=%u unreadable=%u select-zero-max=%lluus op=%s\n",
            (unsigned long long) elapsed,
            (unsigned long long) (cpu_valid ? after_cpu - before_cpu : 0),
            (unsigned) cpu_valid, probe_nonblock_checks, probe_nonblock_bad,
            probe_nonblock_unreadable, (unsigned long long) probe_select_zero_max,
            poll ? "poll" : "perform");
        psp_log_printf("tilefinch-transport-scheduling: priority=%d preempt=%u interrupt=%u release=%u\n",
            before.currentPriority,
            (unsigned) (after.threadPreemptCount - before.threadPreemptCount),
            (unsigned) (after.intrPreemptCount - before.intrPreemptCount),
            (unsigned) (after.releaseCount - before.releaseCount));
        const char *const *names = probe_names;
        for (unsigned i = 0; i < PROBE_COUNT; i++) {
            const ProbeCall *entry = &calls[i];
            psp_log_printf("tilefinch-transport-primitive: kind=%s calls=%u total=%lluus max=%lluus fd=%d\n",
                names[i], entry->calls, (unsigned long long) entry->total,
                (unsigned long long) entry->maximum, entry->fd);
        }
    }
    atomic_store_explicit(&probe_owner, -1, memory_order_release);
    errno = saved_errno;
}

/* Preserve the primitive's errno even when timing uses PSP services. Timings
   are inclusive: DNS may internally call another wrapped primitive. */
#define PROBE_RETURN(type, kind, descriptor, expression) \
    if (!probe_active()) return (expression); \
    uint64_t start = probe_now(); \
    int previous_kind = probe_inflight_kind; \
    int previous_fd = probe_inflight_fd; \
    uint64_t previous_start = probe_inflight_start; \
    probe_inflight_start = start; \
    probe_inflight_fd = (descriptor); \
    probe_inflight_kind = (kind); \
    type result = (expression); \
    probe_inflight_kind = previous_kind; \
    probe_inflight_fd = previous_fd; \
    probe_inflight_start = previous_start; \
    int saved_errno = errno; \
    probe_record(kind, start, descriptor); \
    errno = saved_errno; \
    return result

extern struct hostent *__real_gethostbyname(const char *);
extern int __real_sceNetInetSelect(int, fd_set *, fd_set *, fd_set *, struct SceNetInetTimeval *);
int __wrap_sceNetInetSelect(int n, fd_set *r, fd_set *w, fd_set *e, struct SceNetInetTimeval *timeout)
{
    /* For net-select the diagnostic argument is the requested timeout in
       microseconds, not a libc descriptor; zero must mean exactly zero. */
    int64_t micros = timeout == NULL ? -1
        : (int64_t) timeout->tv_sec * 1000000 + timeout->tv_usec;
    int requested = micros > INT_MAX ? INT_MAX : micros < INT_MIN ? INT_MIN : (int) micros;
    PROBE_RETURN(int, PROBE_NET_SELECT, requested, __real_sceNetInetSelect(n, r, w, e, timeout));
}
extern int __real_sceKernelWaitSema(SceUID, int, SceUInt *);
int __wrap_sceKernelWaitSema(SceUID id, int count, SceUInt *timeout)
{ PROBE_RETURN(int, PROBE_SEMA, id, __real_sceKernelWaitSema(id, count, timeout)); }
extern int __real_sceKernelDelayThread(SceUInt);
int __wrap_sceKernelDelayThread(SceUInt delay)
{ PROBE_RETURN(int, PROBE_DELAY, (int) delay, __real_sceKernelDelayThread(delay)); }
struct hostent *__wrap_gethostbyname(const char *name)
{ PROBE_RETURN(struct hostent *, PROBE_DNS, -1, __real_gethostbyname(name)); }
extern int __real_connect(int, const struct sockaddr *, socklen_t);
int __wrap_connect(int fd, const struct sockaddr *address, socklen_t length)
{ PROBE_RETURN(int, PROBE_CONNECT, fd, __real_connect(fd, address, length)); }
extern ssize_t __real_recv(int, void *, size_t, int);
ssize_t __wrap_recv(int fd, void *data, size_t length, int flags)
{ PROBE_RETURN(ssize_t, PROBE_RECV, fd, __real_recv(fd, data, length, flags)); }
/* TLS session reuse, seen from the Mbed TLS calls libcurl makes: a session
   offered to a new connection (and whether Mbed TLS accepted it), and a
   session captured for libcurl's cache. Counted on every thread. */
struct mbedtls_ssl_context;
struct mbedtls_ssl_session;
extern int __real_mbedtls_ssl_set_session(struct mbedtls_ssl_context *,
                                          const struct mbedtls_ssl_session *);
extern int __real_mbedtls_ssl_get_session(const struct mbedtls_ssl_context *,
                                          struct mbedtls_ssl_session *);
static volatile unsigned probe_tls_offers;
static volatile unsigned probe_tls_offer_failures;
static volatile int probe_tls_offer_last_error;
static volatile unsigned probe_tls_captures;
static volatile unsigned probe_tls_capture_failures;

int __wrap_mbedtls_ssl_set_session(struct mbedtls_ssl_context *ssl,
                                   const struct mbedtls_ssl_session *session)
{
    int result = __real_mbedtls_ssl_set_session(ssl, session);
    (void) __sync_fetch_and_add(result == 0 ? &probe_tls_offers
                                            : &probe_tls_offer_failures, 1u);
    if (result != 0) probe_tls_offer_last_error = result;
    return result;
}

int __wrap_mbedtls_ssl_get_session(const struct mbedtls_ssl_context *ssl,
                                   struct mbedtls_ssl_session *session)
{
    int result = __real_mbedtls_ssl_get_session(ssl, session);
    (void) __sync_fetch_and_add(result == 0 ? &probe_tls_captures
                                            : &probe_tls_capture_failures, 1u);
    return result;
}

/* Tickets and completed handshakes per host class: googlevideo (media) and
   everything else. Index 0 = other, 1 = googlevideo. */
extern const char *mbedtls_ssl_get_hostname_pointer(
    const struct mbedtls_ssl_context *);
extern int __real_mbedtls_ssl_read(struct mbedtls_ssl_context *,
                                   unsigned char *, size_t);
extern int __real_mbedtls_ssl_handshake(struct mbedtls_ssl_context *);
static volatile unsigned probe_tls_tickets[2];
static volatile unsigned probe_tls_handshakes[2];
static volatile unsigned probe_tls12_handshakes[2];
static volatile unsigned probe_tls_reads[2];
static volatile unsigned probe_tls_read_kib[2];
static volatile int probe_tls_first_error[2];
extern const char *mbedtls_ssl_get_version(const struct mbedtls_ssl_context *);

static unsigned probe_tls_host_class(const struct mbedtls_ssl_context *ssl)
{
    const char *host = mbedtls_ssl_get_hostname_pointer(ssl);
    return host != NULL && strstr(host, ".googlevideo.com") != NULL ? 1u : 0u;
}

int __wrap_mbedtls_ssl_read(struct mbedtls_ssl_context *ssl,
                            unsigned char *buffer, size_t length)
{
    int result = __real_mbedtls_ssl_read(ssl, buffer, length);
    unsigned host_class = probe_tls_host_class(ssl);
    (void) __sync_fetch_and_add(&probe_tls_reads[host_class], 1u);
    if (result > 0)
        (void) __sync_fetch_and_add(&probe_tls_read_kib[host_class],
                                    (unsigned) result / 1024u);
    else if (result == -0x7B00) /* MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET */
        (void) __sync_fetch_and_add(&probe_tls_tickets[host_class], 1u);
    else if (result != -0x6900 /* WANT_READ */ && result != 0
             && probe_tls_first_error[host_class] == 0)
        probe_tls_first_error[host_class] = result;
    return result;
}

int __wrap_mbedtls_ssl_handshake(struct mbedtls_ssl_context *ssl)
{
    int result = __real_mbedtls_ssl_handshake(ssl);
    if (result == 0) {
        unsigned host_class = probe_tls_host_class(ssl);
        (void) __sync_fetch_and_add(&probe_tls_handshakes[host_class], 1u);
        const char *version = mbedtls_ssl_get_version(ssl);
        if (version != NULL && strcmp(version, "TLSv1.2") == 0)
            (void) __sync_fetch_and_add(
                &probe_tls12_handshakes[host_class], 1u);
    }
    return result;
}

void psp_transport_probe_tls_sessions(char *output, size_t size)
{
    if (output == NULL || size == 0) return;
    snprintf(output, size,
             "offered=%u offer-failures=%u last-offer-error=-0x%04x "
             "captured=%u capture-failures=%u "
             "handshakes=other:%u/media:%u tls12=other:%u/media:%u "
             "tickets=other:%u/media:%u reads=other:%u/media:%u "
             "read-kib=other:%u/media:%u first-read-error=-0x%04x/-0x%04x",
             probe_tls_offers, probe_tls_offer_failures,
             (unsigned) -probe_tls_offer_last_error,
             probe_tls_captures, probe_tls_capture_failures,
             probe_tls_handshakes[0], probe_tls_handshakes[1],
             probe_tls12_handshakes[0], probe_tls12_handshakes[1],
             probe_tls_tickets[0], probe_tls_tickets[1],
             probe_tls_reads[0], probe_tls_reads[1],
             probe_tls_read_kib[0], probe_tls_read_kib[1],
             (unsigned) -probe_tls_first_error[0],
             (unsigned) -probe_tls_first_error[1]);
}

extern int __real_close(int);
int __wrap_close(int fd)
{ PROBE_RETURN(int, PROBE_CLOSE, fd, __real_close(fd)); }

/* "kind/elapsed-us/fd", or "-" when the transport thread is inside none. */
void psp_transport_probe_inflight(char *output, size_t size)
{
    if (output == NULL || size == 0) return;
    int kind = probe_inflight_kind;
    uint64_t started = probe_inflight_start;
    int fd = probe_inflight_fd;
    uint64_t now = probe_now();
    if (kind < 0 || kind >= PROBE_COUNT) {
        snprintf(output, size, "-");
        return;
    }
    snprintf(output, size, "%s/%lluus/fd%d", probe_names[kind],
             (unsigned long long) (now >= started ? now - started : 0), fd);
}

extern ssize_t __real_send(int, const void *, size_t, int);
ssize_t __wrap_send(int fd, const void *data, size_t length, int flags)
{ PROBE_RETURN(ssize_t, PROBE_SEND, fd, __real_send(fd, data, length, flags)); }

extern int __real_select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int __wrap_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout)
{
    if (!probe_active()) return __real_select(nfds, readfds, writefds, errorfds, timeout);
    bool zero = timeout != NULL && timeout->tv_sec == 0 && timeout->tv_usec == 0;
    uint64_t start = probe_now();
    int result = __real_select(nfds, readfds, writefds, errorfds, timeout);
    int saved_errno = errno;
    uint64_t elapsed = probe_now() - start;
    if (zero && elapsed > probe_select_zero_max) probe_select_zero_max = elapsed;
    probe_record(PROBE_SELECT, start, nfds - 1);
    errno = saved_errno;
    return result;
}

/* curl makes a socket nonblocking with fcntl (curlx_nonblock, which is
   inside the LTO objects and cannot be wrapped itself): read the mode back
   from the firmware. */
extern int __real_fcntl(int, int, ...);
int __wrap_fcntl(int fd, int cmd, ...)
{
    int value = 0;
    if (cmd != F_GETFL && cmd != F_GETFD) {
        va_list arguments;
        va_start(arguments, cmd);
        value = va_arg(arguments, int);
        va_end(arguments);
    }
    int result = __real_fcntl(fd, cmd, value), saved_errno = errno;
    bool nonblock = cmd == F_SETFL && (value & O_NONBLOCK) != 0;
    if (result == 0 && nonblock && probe_active()) {
        int mode = -1;
        socklen_t length = sizeof(mode);
        probe_nonblock_checks++;
        /* libc maps curl's descriptor to the firmware socket. Passing fd
           straight to sceNetInetGetsockopt would inspect a different socket. */
        if (getsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &mode, &length) < 0 || length != sizeof(mode))
            probe_nonblock_unreadable++;
        else if (!mode) probe_nonblock_bad++;
    }
    errno = saved_errno;
    return result;
}
