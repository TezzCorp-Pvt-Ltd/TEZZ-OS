/* Freestanding IPv4 / ARP / DHCPv4 / ICMP / UDP-DNS / TCP / HTTP/1.1 stack
 * plus Wi-Fi PCI hardware metadata for TEZZOS. */
#include <stddef.h>
#include <stdint.h>

#define ABI __attribute__((ms_abi))

extern int64_t ABI pci__get_count(void), ABI pci__get_bus(int64_t), ABI pci__get_dev(int64_t), ABI pci__get_func(int64_t);
extern int64_t ABI pci__read_32(int64_t, int64_t, int64_t, int64_t);
extern int64_t ABI pit__uptime_ms(void), ABI serial__log(const char *, const char *);
extern void *memcpy(void *, const void *, size_t), *memset(void *, int, size_t);

static int net_memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = a, *q = b;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != q[i]) return (int)p[i] - (int)q[i];
    }
    return 0;
}

static void *net_memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dst;
}

extern int tezz_nic_start(void);
extern int tezz_nic_is_pch(void);
extern int tezz_nic_present(void);
extern int tezz_nic_link_up(void);
extern const char *tezz_nic_name(void);
extern uint16_t tezz_nic_vid(void);
extern uint16_t tezz_nic_did(void);
extern void tezz_nic_mac(uint8_t out[6]);
extern int tezz_nic_send(const uint8_t *frame, unsigned len);
extern int tezz_nic_recv(uint8_t *out, unsigned max_len);

enum { ABSENT = 0, DOWN = 1, CONFIGURING = 2, BOUND = 3 };
static uint32_t state, ip, gateway, dns, netmask, received, sent, transaction, offer, server;
static int64_t retry_ms, expiry_ms;
static uint8_t rx_pkt[1600];

/* ARP cache */
typedef struct { uint32_t ip; uint8_t mac[6]; int valid; } ArpEntry;
static ArpEntry arp_cache[16];
static unsigned arp_cursor;

/* DNS state */
static uint32_t dns_result_ip;
static uint16_t dns_query_id;
static int dns_done;
static char dns_cache_host[64];
static uint32_t dns_cache_ip;

/* TCP single-connection client state */
enum { TCP_CLOSED = 0, TCP_SYN_SENT = 1, TCP_ESTABLISHED = 2, TCP_FIN_WAIT = 3, TCP_REMOTE_CLOSED = 4 };
static int tcp_state;
static uint32_t tcp_remote_ip, tcp_snd_nxt, tcp_snd_una, tcp_rcv_nxt;
static uint16_t tcp_local_port = 49152, tcp_remote_port;
static uint8_t tcp_remote_mac[6];
static uint8_t tcp_rx_buf[49152];
static unsigned tcp_rx_len;

/* Wi-Fi PCI discovery cache */
static int wifi_scanned, wifi_present;
static uint16_t wifi_vid, wifi_did;

static uint16_t u16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t u32(const uint8_t *p) { return ((uint32_t)u16(p) << 16) | u16(p + 2); }
static void put16(uint8_t *p, unsigned n) { p[0] = (uint8_t)(n >> 8); p[1] = (uint8_t)n; }
static void put32(uint8_t *p, uint32_t n) { put16(p, n >> 16); put16(p + 2, n); }

static uint16_t checksum(const uint8_t *p, unsigned n, uint32_t sum) {
    while (n >= 2) { sum += u16(p); n -= 2; p += 2; }
    if (n) sum += (uint32_t)*p << 8;
    while (sum >> 16) sum = (sum & 65535u) + (sum >> 16);
    return (uint16_t)~sum;
}

static void cstr_copy(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    size_t i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    }
    dst[i] = 0;
}

static int cstr_icmp_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return 1;
}

static void send_eth(uint8_t *frame, unsigned len) {
    if (tezz_nic_send(frame, len) == 0) sent++;
}

static void arp_put(uint32_t addr, const uint8_t *mac) {
    if (!addr) return;
    for (unsigned i = 0; i < 16; ++i) {
        if (arp_cache[i].valid && arp_cache[i].ip == addr) {
            memcpy(arp_cache[i].mac, mac, 6);
            return;
        }
    }
    arp_cache[arp_cursor] = (ArpEntry){addr, {0}, 1};
    memcpy(arp_cache[arp_cursor].mac, mac, 6);
    arp_cursor = (arp_cursor + 1) & 15;
}

static int arp_get(uint32_t addr, uint8_t mac[6]) {
    for (unsigned i = 0; i < 16; ++i) {
        if (arp_cache[i].valid && arp_cache[i].ip == addr) {
            memcpy(mac, arp_cache[i].mac, 6);
            return 1;
        }
    }
    return 0;
}

static void arp_send_request(uint32_t target_ip) {
    uint8_t frame[42];
    uint8_t mac[6];
    tezz_nic_mac(mac);
    memset(frame, 255, 6);
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, 0x0806);
    uint8_t *a = frame + 14;
    put16(a, 1); put16(a + 2, 0x0800);
    a[4] = 6; a[5] = 4; put16(a + 6, 1);
    memcpy(a + 8, mac, 6);
    put32(a + 14, ip);
    memset(a + 18, 0, 6);
    put32(a + 24, target_ip);
    send_eth(frame, 42);
}

static void dhcp_send(int request) {
    uint8_t frame[342] = {0}, mac[6];
    tezz_nic_mac(mac);
    uint8_t *v = frame + 14, *udp = v + 20, *p = udp + 8;
    memset(frame, 255, 6); put16(frame + 12, 0x0800);
    v[0] = 0x45; put16(v + 2, 328); v[8] = 64; v[9] = 17;
    put32(v + 16, 0xffffffffu); put16(v + 10, checksum(v, 20, 0));
    put16(udp, 68); put16(udp + 2, 67); put16(udp + 4, 308);
    p[0] = 1; p[1] = 1; p[2] = 6; put32(p + 4, transaction);
    put16(p + 10, 0x8000); memcpy(p + 28, mac, 6); put32(p + 236, 0x63825363u);
    uint8_t *opt = p + 240;
    *opt++ = 53; *opt++ = 1; *opt++ = request ? 3 : 1;
    if (request) {
        *opt++ = 50; *opt++ = 4; put32(opt, offer); opt += 4;
        *opt++ = 54; *opt++ = 4; put32(opt, server); opt += 4;
    }
    *opt++ = 55; *opt++ = 4; *opt++ = 1; *opt++ = 3; *opt++ = 6; *opt++ = 51; *opt = 255;
    send_eth(frame, sizeof(frame));
}

static void dhcp_receive(const uint8_t *p, unsigned n, int64_t now) {
    uint8_t mac[6];
    tezz_nic_mac(mac);
    if (n < 241 || p[0] != 2 || p[1] != 1 || p[2] != 6 ||
        u32(p + 4) != transaction || u32(p + 236) != 0x63825363u) return;
    for (int i = 0; i < 6; i++) if (p[28 + i] != mac[i]) return;
    uint32_t type = 0, host = 0, mask = 0, router = 0, resolver = 0, lease = 3600;
    for (unsigned i = 240; i < n;) {
        unsigned option = p[i++];
        if (option == 255) break;
        if (!option) continue;
        if (i >= n) return;
        unsigned size = p[i++];
        if (size > n - i) return;
        if (option == 53 && size == 1) type = p[i];
        if (size >= 4) {
            if (option == 54) host = u32(p + i);
            if (option == 1) mask = u32(p + i);
            if (option == 3) router = u32(p + i);
            if (option == 6) resolver = u32(p + i);
            if (option == 51) lease = u32(p + i);
        }
        i += size;
    }
    uint32_t address = u32(p + 16);
    if (!host || !address || address >= 0xe0000000u) return;
    if (type == 2 && !offer) {
        offer = address; server = host;
        dhcp_send(1);
    } else if (type == 5 && offer == address && host == server && lease) {
        ip = address; gateway = router; dns = resolver; netmask = mask;
        state = BOUND;
        expiry_ms = now + (int64_t)lease * 1000LL;
        offer = 0;
        retry_ms = now + (int64_t)lease * 500LL;
        serial__log("Ethernet", "DHCP lease acquired");
    }
}

static void udp_send(const uint8_t dst_mac[6], uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                     const uint8_t *payload, unsigned len) {
    if (len > 1472) return;
    uint8_t frame[1514];
    uint8_t mac[6];
    tezz_nic_mac(mac);
    memcpy(frame, dst_mac, 6);
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, 0x0800);
    uint8_t *v = frame + 14;
    memset(v, 0, 20);
    v[0] = 0x45;
    put16(v + 2, 28 + len);
    v[8] = 64; v[9] = 17;
    put32(v + 12, ip); put32(v + 16, dst_ip);
    put16(v + 10, checksum(v, 20, 0));
    uint8_t *u = v + 20;
    put16(u, src_port); put16(u + 2, dst_port); put16(u + 4, 8 + len); put16(u + 6, 0);
    if (len) memcpy(u + 8, payload, len);
    uint32_t pseudo = (ip >> 16) + (ip & 0xFFFFu) + (dst_ip >> 16) + (dst_ip & 0xFFFFu) + 17u + 8u + len;
    uint16_t sum = checksum(u, 8 + len, pseudo);
    put16(u + 6, sum ? sum : 0xFFFFu);
    send_eth(frame, 14 + 28 + len);
}

static void tcp_send_segment(uint8_t flags, const uint8_t *data, unsigned len) {
    if (len > 1400) return;
    uint8_t frame[1514];
    uint8_t mac[6];
    tezz_nic_mac(mac);
    unsigned opt_len = (flags & 0x02) ? 4u : 0u;
    unsigned tcp_hdr = 20u + opt_len;
    unsigned ip_len = 20u + tcp_hdr + len;
    memcpy(frame, tcp_remote_mac, 6);
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, 0x0800);
    uint8_t *v = frame + 14;
    memset(v, 0, 20);
    v[0] = 0x45; put16(v + 2, ip_len); v[8] = 64; v[9] = 6;
    put32(v + 12, ip); put32(v + 16, tcp_remote_ip);
    put16(v + 10, checksum(v, 20, 0));
    uint8_t *t = v + 20;
    memset(t, 0, tcp_hdr);
    put16(t, tcp_local_port);
    put16(t + 2, tcp_remote_port);
    put32(t + 4, tcp_snd_nxt);
    put32(t + 8, tcp_rcv_nxt);
    t[12] = (uint8_t)((tcp_hdr / 4) << 4);
    t[13] = flags;
    put16(t + 14, 32768);
    if (opt_len == 4) { t[20] = 2; t[21] = 4; put16(t + 22, 1460); }
    if (len) memcpy(t + tcp_hdr, data, len);
    uint32_t pseudo = (ip >> 16) + (ip & 0xFFFFu) + (tcp_remote_ip >> 16) + (tcp_remote_ip & 0xFFFFu) +
                      6u + tcp_hdr + len;
    put16(t + 16, checksum(t, tcp_hdr + len, pseudo));
    send_eth(frame, 14 + ip_len);
}

static unsigned dns_skip_name(const uint8_t *msg, unsigned len, unsigned off) {
    unsigned jumps = 0;
    while (off < len && jumps++ < 32) {
        uint8_t c = msg[off];
        if (c == 0) return off + 1;
        if ((c & 0xC0u) == 0xC0u) return off + 2 <= len ? off + 2 : len + 1;
        off += 1 + c;
    }
    return len + 1;
}

static void dns_receive(const uint8_t *msg, unsigned len) {
    if (len < 12 || u16(msg) != dns_query_id || !(msg[2] & 0x80u)) return;
    if ((msg[3] & 0x0Fu) != 0) { dns_result_ip = 0; dns_done = 1; return; }
    unsigned qd = u16(msg + 4), an = u16(msg + 6);
    unsigned off = 12;
    for (unsigned i = 0; i < qd; ++i) {
        off = dns_skip_name(msg, len, off);
        off += 4;
        if (off > len) return;
    }
    for (unsigned i = 0; i < an; ++i) {
        off = dns_skip_name(msg, len, off);
        if (off + 10 > len) return;
        uint16_t rtype = u16(msg + off);
        uint16_t rclass = u16(msg + off + 2);
        uint16_t rdlen = u16(msg + off + 8);
        off += 10;
        if (off + rdlen > len) return;
        if (rtype == 1 && rclass == 1 && rdlen == 4) {
            dns_result_ip = u32(msg + off);
            dns_done = 1;
            return;
        }
        off += rdlen;
    }
    dns_done = 1;
}

static void tcp_receive(uint32_t src_ip, const uint8_t *t, unsigned len) {
    if (len < 20 || tcp_state == TCP_CLOSED || src_ip != tcp_remote_ip) return;
    if (u16(t) != tcp_remote_port || u16(t + 2) != tcp_local_port) return;
    unsigned hdr_len = (unsigned)(t[12] >> 4) * 4u;
    if (hdr_len < 20 || hdr_len > len) return;
    uint32_t seq = u32(t + 4);
    uint32_t ack = u32(t + 8);
    uint8_t flags = t[13];
    const uint8_t *payload = t + hdr_len;
    unsigned plen = len - hdr_len;

    if (flags & 0x04) { /* RST */
        tcp_state = TCP_REMOTE_CLOSED;
        return;
    }
    if (tcp_state == TCP_SYN_SENT) {
        if ((flags & 0x12) == 0x12 && ack == tcp_snd_nxt) {
            tcp_snd_una = ack;
            tcp_rcv_nxt = seq + 1;
            tcp_state = TCP_ESTABLISHED;
            tcp_send_segment(0x10, NULL, 0);
        }
        return;
    }
    if (flags & 0x10) {
        if (ack > tcp_snd_una && ack <= tcp_snd_nxt) tcp_snd_una = ack;
    }
    if (plen > 0 && seq == tcp_rcv_nxt) {
        unsigned avail = sizeof(tcp_rx_buf) - 1 - tcp_rx_len;
        unsigned take = plen < avail ? plen : avail;
        if (take) {
            memcpy(tcp_rx_buf + tcp_rx_len, payload, take);
            tcp_rx_len += take;
            tcp_rx_buf[tcp_rx_len] = 0;
        }
        tcp_rcv_nxt += plen;
        tcp_send_segment(0x10, NULL, 0);
    } else if (plen > 0 && seq < tcp_rcv_nxt) {
        tcp_send_segment(0x10, NULL, 0);
    }
    if ((flags & 0x01) && (seq + plen == tcp_rcv_nxt)) {
        tcp_rcv_nxt += 1;
        tcp_send_segment(0x10, NULL, 0);
        tcp_state = TCP_REMOTE_CLOSED;
    }
}

static void receive_frame(uint8_t *frame, unsigned n, int64_t now) {
    if (n < 42 || n > 1514) return;
    uint16_t eth_type = u16(frame + 12);
    uint8_t *v = frame + 14;
    if (eth_type == 0x0806) {
        if (u32(v) != 0x00010800u || u16(v + 4) != 0x0604u) return;
        uint16_t op = u16(v + 6);
        arp_put(u32(v + 14), v + 8);
        if (state == BOUND && op == 1 && u32(v + 24) == ip) {
            uint8_t mac[6];
            tezz_nic_mac(mac);
            memcpy(frame, frame + 6, 6);
            put16(v + 6, 2);
            memcpy(v + 18, v + 8, 10);
            memcpy(v + 8, mac, 6);
            put32(v + 14, ip);
            send_eth(frame, 42);
        }
        return;
    }
    if (eth_type != 0x0800 || v[0] != 0x45) return;
    unsigned len = u16(v + 2);
    if ((u16(v + 6) & 0x3FFFu) || len < 28 || len > n - 14 || checksum(v, 20, 0)) return;
    uint32_t src_ip = u32(v + 12);
    uint32_t dst_ip = u32(v + 16);
    arp_put(src_ip, frame + 6);
    uint8_t *payload = v + 20;
    if (v[9] == 17) {
        if (len < 28) return;
        uint16_t sport = u16(payload), dport = u16(payload + 2);
        unsigned ulen = u16(payload + 4);
        if (ulen < 8 || ulen > len - 20) return;
        if (sport == 67 && dport == 68) {
            dhcp_receive(payload + 8, ulen - 8, now);
        } else if (state == BOUND && dst_ip == ip && sport == 53 && dport == 53053) {
            dns_receive(payload + 8, ulen - 8);
        }
    } else if (state == BOUND && dst_ip == ip && v[9] == 1) {
        if (u16(payload) == 0x0800 && !checksum(payload, len - 20, 0)) {
            memcpy(frame, frame + 6, 6);
            put32(v + 16, src_ip); put32(v + 12, ip);
            v[8] = 64; put16(v + 10, 0); put16(v + 10, checksum(v, 20, 0));
            payload[0] = 0; put16(payload + 2, 0); put16(payload + 2, checksum(payload, len - 20, 0));
            send_eth(frame, 14 + len);
        }
    } else if (state == BOUND && dst_ip == ip && v[9] == 6) {
        tcp_receive(src_ip, payload, len - 20);
    }
}

void tezz_net_poll(void) {
    static int started, pch = -1;
    if (!started) {
        if (pch < 0) pch = tezz_nic_is_pch();
        if (pch && pit__uptime_ms() < 2500) return;
        started = 1;
        if (tezz_nic_start()) state = DOWN;
    }
    if (!tezz_nic_present()) return;
    uint8_t mac[6];
    tezz_nic_mac(mac);
    int64_t now = pit__uptime_ms();
    if (!tezz_nic_link_up()) {
        if (state != DOWN) {
            serial__log("Ethernet", "Link down");
            memset(arp_cache, 0, sizeof(arp_cache));
            gateway = dns = netmask = server = 0;
        }
        state = DOWN; ip = offer = 0; retry_ms = 0;
        return;
    }
    if (state == DOWN || (state == BOUND && now >= expiry_ms)) {
        state = CONFIGURING; ip = offer = 0; retry_ms = 0;
    }
    if (now >= retry_ms) {
        transaction = (transaction + 1) ^ ((uint32_t)now << 8) ^ u32(mac + 2);
        offer = 0; retry_ms = now + 4000;
        dhcp_send(0);
    }
    int n;
    for (int i = 0; i < 16 && (n = tezz_nic_recv(rx_pkt, sizeof(rx_pkt))) > 0; ++i) {
        received++;
        receive_frame(rx_pkt, (unsigned)n, now);
    }
}

static int resolve_mac(uint32_t target_ip, uint8_t mac_out[6]) {
    uint32_t hop = ((target_ip & netmask) == (ip & netmask) || !gateway) ? target_ip : gateway;
    if (arp_get(hop, mac_out)) return 1;
    for (int tries = 0; tries < 4; ++tries) {
        arp_send_request(hop);
        int64_t deadline = pit__uptime_ms() + 450;
        while (pit__uptime_ms() < deadline) {
            tezz_net_poll();
            if (arp_get(hop, mac_out)) return 1;
            __asm__ volatile("pause");
        }
    }
    return 0;
}

static int parse_ipv4(const char *s, uint32_t *out) {
    if (!s || !*s) return 0;
    uint32_t parts[4] = {0};
    int idx = 0, digits = 0;
    for (const char *p = s; *p; ++p) {
        if (*p >= '0' && *p <= '9') {
            parts[idx] = parts[idx] * 10u + (uint32_t)(*p - '0');
            if (parts[idx] > 255u) return 0;
            digits++;
        } else if (*p == '.' && digits > 0 && idx < 3) {
            idx++; digits = 0;
        } else {
            return 0;
        }
    }
    if (idx != 3 || digits == 0) return 0;
    *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return 1;
}

static uint32_t resolve_host(const char *host) {
    uint32_t addr = 0;
    if (parse_ipv4(host, &addr)) return addr;
    if (dns_cache_ip && dns_cache_host[0]) {
        int eq = 1;
        for (int i = 0; i < 64; ++i) {
            if (dns_cache_host[i] != host[i]) { eq = 0; break; }
            if (!host[i]) break;
        }
        if (eq) return dns_cache_ip;
    }
    uint32_t server_ip = dns ? dns : (gateway ? gateway : 0x01010101u);
    uint8_t mac[6];
    if (!resolve_mac(server_ip, mac)) return 0;

    uint8_t q[128];
    memset(q, 0, sizeof(q));
    dns_query_id++;
    if (!dns_query_id) dns_query_id = 1;
    put16(q, dns_query_id);
    put16(q + 2, 0x0100); /* RD */
    put16(q + 4, 1);
    unsigned pos = 12;
    const char *s = host;
    while (*s && pos + 6 < sizeof(q)) {
        const char *dot = s;
        while (*dot && *dot != '.') dot++;
        unsigned l = (unsigned)(dot - s);
        if (l == 0 || l > 63 || pos + 1 + l + 5 >= sizeof(q)) return 0;
        q[pos++] = (uint8_t)l;
        memcpy(q + pos, s, l);
        pos += l;
        s = *dot == '.' ? dot + 1 : dot;
    }
    q[pos++] = 0;
    put16(q + pos, 1); put16(q + pos + 2, 1);
    pos += 4;

    dns_done = 0;
    dns_result_ip = 0;
    for (int tries = 0; tries < 3 && !dns_done; ++tries) {
        udp_send(mac, server_ip, 53053, 53, q, pos);
        int64_t deadline = pit__uptime_ms() + 1200;
        while (pit__uptime_ms() < deadline && !dns_done) {
            tezz_net_poll();
            __asm__ volatile("pause");
        }
    }
    if (dns_done && dns_result_ip) {
        cstr_copy(dns_cache_host, sizeof(dns_cache_host), host);
        dns_cache_ip = dns_result_ip;
    }
    return dns_done ? dns_result_ip : 0;
}

static unsigned html_to_text(const char *in, unsigned in_len, char *out, unsigned out_cap) {
    unsigned w = 0;
    int in_tag = 0, skip_block = 0, last_nl = 1, last_sp = 1;
    for (unsigned i = 0; i < in_len && w + 2 < out_cap; ++i) {
        char c = in[i];
        if (!in_tag && c == '<') {
            in_tag = 1;
            if (i + 7 < in_len && (cstr_icmp_n(in + i + 1, "script", 6) || cstr_icmp_n(in + i + 1, "style", 5)))
                skip_block = 1;
            if (i + 8 < in_len && (cstr_icmp_n(in + i + 1, "/script", 7) || cstr_icmp_n(in + i + 1, "/style", 6)))
                skip_block = 0;
            if (!skip_block && i + 3 < in_len &&
                (cstr_icmp_n(in + i + 1, "br", 2) || cstr_icmp_n(in + i + 1, "p>", 2) ||
                 cstr_icmp_n(in + i + 1, "/p", 2) || cstr_icmp_n(in + i + 1, "/h", 2) ||
                 cstr_icmp_n(in + i + 1, "/d", 2) || cstr_icmp_n(in + i + 1, "li", 2) ||
                 cstr_icmp_n(in + i + 1, "/t", 2))) {
                if (!last_nl) { out[w++] = '\n'; last_nl = 1; last_sp = 1; }
            }
            continue;
        }
        if (in_tag) {
            if (c == '>') in_tag = 0;
            continue;
        }
        if (skip_block) continue;
        if (c == '&') {
            if (i + 5 <= in_len && !net_memcmp(in + i, "&amp;", 5)) { c = '&'; i += 4; }
            else if (i + 4 <= in_len && !net_memcmp(in + i, "&lt;", 4)) { c = '<'; i += 3; }
            else if (i + 4 <= in_len && !net_memcmp(in + i, "&gt;", 4)) { c = '>'; i += 3; }
            else if (i + 6 <= in_len && !net_memcmp(in + i, "&quot;", 6)) { c = '"'; i += 5; }
            else if (i + 6 <= in_len && !net_memcmp(in + i, "&nbsp;", 6)) { c = ' '; i += 5; }
        }
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!last_sp && !last_nl) { out[w++] = ' '; last_sp = 1; }
            continue;
        }
        if ((unsigned char)c >= 32 && (unsigned char)c < 127) {
            out[w++] = c;
            last_nl = 0;
            last_sp = 0;
        }
    }
    out[w] = 0;
    return w;
}

static void decode_chunked(char *buf, unsigned *len_inout) {
    unsigned n = *len_inout, r = 0, w = 0;
    while (r < n) {
        unsigned chunk = 0;
        int any = 0;
        while (r < n && buf[r] != '\r' && buf[r] != '\n' && buf[r] != ';') {
            char c = buf[r++];
            unsigned v = 0;
            if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = (unsigned)(c - 'A' + 10);
            else { *len_inout = n; return; }
            chunk = (chunk << 4) | v;
            any = 1;
        }
        while (r < n && buf[r] != '\n') r++;
        if (r < n && buf[r] == '\n') r++;
        if (!any || chunk == 0) break;
        if (chunk > n - r) chunk = n - r;
        net_memmove(buf + w, buf + r, chunk);
        w += chunk;
        r += chunk;
        if (r + 1 < n && buf[r] == '\r' && buf[r + 1] == '\n') r += 2;
        else if (r < n && buf[r] == '\n') r++;
    }
    buf[w] = 0;
    *len_inout = w;
}

int64_t ABI tezz_http_get(const char *url, char *out_buf, int64_t out_cap, char *status_buf, int64_t status_cap) {
    if (!url || !out_buf || out_cap < 64) return -1;
    out_buf[0] = 0;
    tezz_net_poll();
    if (state != BOUND) {
        cstr_copy(status_buf, (size_t)status_cap,
                  state == ABSENT ? "No supported Ethernet device" :
                  state == DOWN ? "Ethernet cable disconnected" : "Waiting for DHCP IPv4 address");
        return -1;
    }

    char current_url[256];
    cstr_copy(current_url, sizeof(current_url), url);

    for (int hop = 0; hop < 3; ++hop) {
        const char *u = current_url;
        if (cstr_icmp_n(u, "https://", 8)) {
            cstr_copy(status_buf, (size_t)status_cap, "HTTPS requires TLS; use http://");
            return -2;
        }
        if (cstr_icmp_n(u, "http://", 7)) u += 7;

        char host[96], path[160];
        unsigned port = 80, hi = 0, pi = 0;
        while (*u && *u != '/' && *u != ':' && hi + 1 < sizeof(host)) host[hi++] = *u++;
        host[hi] = 0;
        if (*u == ':') {
            u++;
            port = 0;
            while (*u >= '0' && *u <= '9') { port = port * 10u + (unsigned)(*u - '0'); u++; }
            if (!port || port > 65535u) port = 80;
        }
        if (*u == '/') {
            while (*u && pi + 1 < sizeof(path)) path[pi++] = *u++;
            path[pi] = 0;
        } else {
            path[0] = '/'; path[1] = 0;
        }
        if (!host[0]) {
            cstr_copy(status_buf, (size_t)status_cap, "Invalid URL");
            return -1;
        }

        cstr_copy(status_buf, (size_t)status_cap, "Resolving host...");
        uint32_t remote = resolve_host(host);
        if (!remote) {
            cstr_copy(status_buf, (size_t)status_cap, "DNS lookup failed");
            return -1;
        }
        if (!resolve_mac(remote, tcp_remote_mac)) {
            cstr_copy(status_buf, (size_t)status_cap, "Gateway ARP timeout");
            return -1;
        }

        tcp_local_port++;
        if (tcp_local_port < 49152) tcp_local_port = 49152;
        tcp_remote_ip = remote;
        tcp_remote_port = (uint16_t)port;
        tcp_snd_nxt = (uint32_t)(pit__uptime_ms() * 1315423911u) ^ 0x41239817u;
        tcp_snd_una = tcp_snd_nxt;
        tcp_rcv_nxt = 0;
        tcp_rx_len = 0;
        tcp_rx_buf[0] = 0;
        tcp_state = TCP_SYN_SENT;

        cstr_copy(status_buf, (size_t)status_cap, "Connecting...");
        int connected = 0;
        for (int tries = 0; tries < 3 && !connected; ++tries) {
            tcp_send_segment(0x02, NULL, 0);
            if (tries == 0) tcp_snd_nxt += 1;
            int64_t deadline = pit__uptime_ms() + 1200;
            while (pit__uptime_ms() < deadline) {
                tezz_net_poll();
                if (tcp_state == TCP_ESTABLISHED) { connected = 1; break; }
                if (tcp_state == TCP_REMOTE_CLOSED) break;
                __asm__ volatile("pause");
            }
            if (tcp_state == TCP_REMOTE_CLOSED) break;
        }
        if (!connected) {
            tcp_state = TCP_CLOSED;
            cstr_copy(status_buf, (size_t)status_cap, "TCP connection failed");
            return -1;
        }

        char req[384];
        unsigned rlen = 0;
        const char *p1 = "GET ";
        while (*p1) req[rlen++] = *p1++;
        for (unsigned i = 0; path[i] && rlen + 40 < sizeof(req); ++i) req[rlen++] = path[i];
        const char *p2 = " HTTP/1.1\r\nHost: ";
        while (*p2) req[rlen++] = *p2++;
        for (unsigned i = 0; host[i] && rlen + 64 < sizeof(req); ++i) req[rlen++] = host[i];
        const char *p3 = "\r\nUser-Agent: TEZZOS/0.1.1\r\nConnection: close\r\n\r\n";
        while (*p3 && rlen + 1 < sizeof(req)) req[rlen++] = *p3++;

        tcp_send_segment(0x18, (const uint8_t *)req, rlen);
        tcp_snd_nxt += rlen;

        int64_t end = pit__uptime_ms() + 4500;
        while (pit__uptime_ms() < end && tcp_state == TCP_ESTABLISHED && tcp_rx_len + 1500 < sizeof(tcp_rx_buf)) {
            tezz_net_poll();
            __asm__ volatile("pause");
        }
        if (tcp_state == TCP_ESTABLISHED) {
            tcp_send_segment(0x11, NULL, 0);
        }
        tcp_state = TCP_CLOSED;

        if (tcp_rx_len == 0) {
            cstr_copy(status_buf, (size_t)status_cap, "Empty HTTP response");
            return -1;
        }

        unsigned hdr_end = 0;
        int found_hdr = 0;
        for (unsigned i = 0; i + 3 < tcp_rx_len; ++i) {
            if (tcp_rx_buf[i] == '\r' && tcp_rx_buf[i + 1] == '\n' &&
                tcp_rx_buf[i + 2] == '\r' && tcp_rx_buf[i + 3] == '\n') {
                hdr_end = i + 4;
                found_hdr = 1;
                break;
            }
        }

        if (!found_hdr) {
            unsigned n = html_to_text((const char *)tcp_rx_buf, tcp_rx_len, out_buf, (unsigned)out_cap);
            cstr_copy(status_buf, (size_t)status_cap, "Loaded");
            return (int64_t)n;
        }

        /* Check HTTP status line & redirect / chunked headers */
        char status_line[64];
        unsigned si = 0;
        while (si < hdr_end && si + 1 < sizeof(status_line) && tcp_rx_buf[si] != '\r' && tcp_rx_buf[si] != '\n') {
            status_line[si] = (char)tcp_rx_buf[si];
            si++;
        }
        status_line[si] = 0;

        int is_redirect = 0, is_chunked = 0, is_html = 1;
        for (unsigned i = 0; i + 10 < hdr_end; ++i) {
            if (cstr_icmp_n((const char *)tcp_rx_buf + i, "location:", 9)) {
                unsigned j = i + 9;
                while (j < hdr_end && tcp_rx_buf[j] == ' ') j++;
                unsigned li = 0;
                while (j < hdr_end && tcp_rx_buf[j] != '\r' && tcp_rx_buf[j] != '\n' && li + 1 < sizeof(current_url)) {
                    current_url[li++] = (char)tcp_rx_buf[j++];
                }
                current_url[li] = 0;
                if (cstr_icmp_n(current_url, "http", 4)) is_redirect = 1;
            }
            if (cstr_icmp_n((const char *)tcp_rx_buf + i, "transfer-encoding:", 18)) {
                unsigned j = i + 18;
                while (j < hdr_end && tcp_rx_buf[j] == ' ') j++;
                if (j + 7 <= hdr_end && cstr_icmp_n((const char *)tcp_rx_buf + j, "chunked", 7)) {
                    is_chunked = 1;
                }
            }
            if (cstr_icmp_n((const char *)tcp_rx_buf + i, "content-type:", 13)) {
                unsigned j = i + 13;
                while (j < hdr_end && tcp_rx_buf[j] == ' ') j++;
                if (cstr_icmp_n((const char *)tcp_rx_buf + j, "text/plain", 10)) is_html = 0;
            }
        }

        if (is_redirect && si >= 12) {
            if (cstr_icmp_n(status_line + 9, "301", 3) || cstr_icmp_n(status_line + 9, "302", 3) ||
                cstr_icmp_n(status_line + 9, "307", 3) || cstr_icmp_n(status_line + 9, "308", 3)) {
                continue;
            }
        }

        char *body = (char *)(tcp_rx_buf + hdr_end);
        unsigned blen = tcp_rx_len - hdr_end;
        if (is_chunked) decode_chunked(body, &blen);

        cstr_copy(status_buf, (size_t)status_cap, status_line[0] ? status_line : "HTTP OK");
        if (!is_html) {
            unsigned copy = blen < (unsigned)out_cap - 1 ? blen : (unsigned)out_cap - 1;
            memcpy(out_buf, body, copy);
            out_buf[copy] = 0;
            return (int64_t)copy;
        }
        return (int64_t)html_to_text(body, blen, out_buf, (unsigned)out_cap);
    }

    cstr_copy(status_buf, (size_t)status_cap, "Too many redirects");
    return -1;
}

int64_t ABI tezz_net_info(int64_t field) {
    switch (field) {
        case 0: return state;
        case 1: return ip;
        case 2: return gateway;
        case 3: return dns;
        case 4: return netmask;
        case 5: return received;
        case 6: return sent;
        case 7: return ((int64_t)tezz_nic_vid() << 16) | tezz_nic_did();
        default: return -1;
    }
}

const char *ABI tezz_net_adapter_name(void) {
    return tezz_nic_name();
}

static void scan_wifi_pci(void) {
    if (wifi_scanned) return;
    wifi_scanned = 1;
    for (int64_t i = 0; i < pci__get_count(); ++i) {
        int64_t b = pci__get_bus(i), d = pci__get_dev(i), f = pci__get_func(i);
        uint32_t cls = (uint32_t)pci__read_32(b, d, f, 8);
        if ((cls >> 24) == 0x02 && ((cls >> 16) & 0xFFu) == 0x80) {
            uint32_t id = (uint32_t)pci__read_32(b, d, f, 0);
            wifi_vid = (uint16_t)(id & 0xFFFFu);
            wifi_did = (uint16_t)(id >> 16);
            wifi_present = 1;
            return;
        }
    }
}

int64_t ABI tezz_wifi_info(int64_t field) {
    scan_wifi_pci();
    if (field == 0) return wifi_present;
    if (field == 1) return ((int64_t)wifi_vid << 16) | wifi_did;
    return 0;
}

const char *ABI tezz_wifi_name(void) {
    scan_wifi_pci();
    if (!wifi_present) return "No Wi-Fi adapter";
    if (wifi_vid == 0x8086 && wifi_did == 0x24FD) return "Intel Dual Band Wireless-AC 8265";
    if (wifi_vid == 0x8086) return "Intel Wireless Adapter";
    return "PCI Wireless Controller";
}
