/* One browser connection. The TezzNative event loop owns TCP, retransmission
 * and response framing. BearSSL owns record and certificate processing. */
#include <stdint.h>
#include <string.h>
#include "bearssl.h"
#include "../vendor/roots.h"

extern int64_t tezz_calendar(void);
static struct {
    br_ssl_client_context client;
    br_x509_minimal_context verifier;
    unsigned char records[BR_SSL_BUFSIZE_BIDI];
    unsigned char request[1024], outgoing[2048];
    size_t request_len, queued;
    int closed;
} tls;

static void wipe(void *ptr, size_t n) {
    volatile unsigned char *p = ptr;
    while (n--) *p++ = 0;
}

void tezz_tls_end(void) {
    wipe(&tls, sizeof tls);
}

/* Do not derive keys from timers, MACs, sequence numbers or the RTC. */
static int seed_engine(br_ssl_engine_context *eng) {
    uint32_t a, b, c, d;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(c & (1u << 30))) return 0;
    uint64_t words[8];
    for (unsigned i = 0; i < 8; ++i) {
        unsigned char ok;
        unsigned tries = 10;
        do {
            __asm__ volatile ("rdrand %0; setc %1" : "=r"(words[i]), "=qm"(ok) :: "cc");
        } while (!ok && --tries);
        if (!ok || words[i] == 0 || words[i] == UINT64_MAX || (i && words[i] == words[i-1])) {
            wipe(words, sizeof words);
            return 0;
        }
    }
    br_ssl_engine_inject_entropy(eng, words, sizeof words);
    wipe(words, sizeof words);
    return 1;
}

/* RTC is UTC. The existing desktop time-zone offset is display-only. */
static int set_time(uint64_t rtc) {
    static const unsigned months[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned year = rtc >> 40, month = (rtc >> 32) & 255, day = (rtc >> 24) & 255;
    unsigned hour = (rtc >> 16) & 255, minute = (rtc >> 8) & 255, second = rtc & 255;
    if (year < 2000 || year > 2099 || !month || month > 12 || !day ||
        day > months[month-1] + (month == 2 && year % 4 == 0) ||
        hour > 23 || minute > 59 || second > 59) return 0;
    unsigned days = 730485 + (year-2000)*365 + (year-2000+3)/4 + day-1;
    for (unsigned i = 1; i < month; ++i)
        days += months[i-1] + (i == 2 && year % 4 == 0);
    br_x509_minimal_set_time(&tls.verifier, days, hour*3600 + minute*60 + second);
    return 1;
}

int tezz_tls_begin(const unsigned char *host, uint32_t n,
                   const unsigned char *request, uint32_t len) {
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
    };
    static const br_hash_class *const hashes[] = {
        &br_sha256_vtable, &br_sha384_vtable, &br_sha512_vtable
    };
    char name[254];
    tezz_tls_end();
    if (!host || !n || n >= sizeof name || !request || !len || len > sizeof tls.request) return -1;
    for (unsigned i = 0; i < n; ++i) {
        unsigned c = host[i];
        if (!(c == '-' || c == '.' || (c >= '0' && c <= '9') ||
              (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return -1;
        name[i] = (char)c;
    }
    name[n] = 0;
    br_ssl_client_zero(&tls.client);
    br_ssl_engine_context *e = &tls.client.eng;
    br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
    br_ssl_engine_add_flags(e, BR_OPT_NO_RENEGOTIATION);
    br_ssl_engine_set_suites(e, suites, sizeof suites / sizeof *suites);
    br_ssl_engine_set_default_rsavrfy(e);
    br_ssl_engine_set_default_ecdsa(e);
    br_ssl_engine_set_default_aes_gcm(e);
    br_ssl_engine_set_default_chapol(e);
    br_ssl_engine_set_prf_sha256(e, br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(e, br_tls12_sha384_prf);

    br_x509_minimal_context *x = &tls.verifier;
    br_x509_minimal_init(x, &br_sha256_vtable, anchors, sizeof anchors / sizeof *anchors);
    br_x509_minimal_set_rsa(x, br_ssl_engine_get_rsavrfy(e));
    br_x509_minimal_set_ecdsa(x, br_ssl_engine_get_ec(e), br_ssl_engine_get_ecdsa(e));
    br_x509_minimal_set_minrsa(x, 256);
    for (unsigned i = 0; i < 3; ++i) {
        br_x509_minimal_set_hash(x, br_sha256_ID + i, hashes[i]);
        br_ssl_engine_set_hash(e, br_sha256_ID + i, hashes[i]);
    }
    br_ssl_engine_set_x509(e, &x->vtable);
    br_ssl_engine_set_buffer(e, tls.records, sizeof tls.records, 1);
    if (!set_time(tezz_calendar())) return -2;
    if (!seed_engine(e)) return -3;
    if (!br_ssl_client_reset(&tls.client, name, 0)) return -1;
    memcpy(tls.request, request, len);
    tls.request_len = len;
    return 0;
}

/* Consume all input (possibly multiple records or part of a record).
 * Return decrypted length or a negative error. No network calls here. */
int tezz_tls_feed(const unsigned char *src, uint32_t len, unsigned char *dst, uint32_t cap) {
    br_ssl_engine_context *e = &tls.client.eng;
    uint32_t used = 0;
    for (;;) {
        unsigned state = br_ssl_engine_current_state(e);
        size_t n;
        unsigned char *p;
        if (state & BR_SSL_CLOSED) {
            int err = br_ssl_engine_last_error(e);
            if (err) return -err;
            if (len || tls.request_len) return -1;
            tls.closed = 1;
            break;
        }
        if (state & BR_SSL_SENDREC) {
            p = br_ssl_engine_sendrec_buf(e, &n);
            if (!n || n > sizeof tls.outgoing - tls.queued) return -1;
            memcpy(tls.outgoing + tls.queued, p, n);
            tls.queued += n;
            br_ssl_engine_sendrec_ack(e, n);
        } else if (state & BR_SSL_RECVAPP) {
            p = br_ssl_engine_recvapp_buf(e, &n);
            if (!n || n > cap - used) return -100;
            memcpy(dst + used, p, n);
            used += n;
            br_ssl_engine_recvapp_ack(e, n);
        } else if (tls.request_len && (state & BR_SSL_SENDAPP)) {
            p = br_ssl_engine_sendapp_buf(e, &n);
            if (n < tls.request_len) return -1;
            memcpy(p, tls.request, tls.request_len);
            br_ssl_engine_sendapp_ack(e, tls.request_len);
            tls.request_len = 0;
            br_ssl_engine_flush(e, 0);
        } else if (len && (state & BR_SSL_RECVREC)) {
            p = br_ssl_engine_recvrec_buf(e, &n);
            if (!n) return -1;
            if (n > len) n = len;
            memcpy(p, src, n);
            br_ssl_engine_recvrec_ack(e, n);
            src += n;
            len -= n;
        } else if (len) return -1;
        else break;
    }
    return (int)used;
}

int tezz_tls_closed(void) { return tls.closed; }

int tezz_tls_output(unsigned char *dst, uint32_t cap) {
    size_t n = tls.queued < cap ? tls.queued : cap;
    memcpy(dst, tls.outgoing, n);
    tls.queued -= n;
    memmove(tls.outgoing, tls.outgoing+n, tls.queued);
    return (int)n;
}
