/* Compile with clang -O2 -ffunction-sections -Ivendor/bearssl/inc and
 * discard unused sections. Only the server clock and packet output run. */
#include <assert.h>
#include <stdio.h>
#include "../drivers/ssh.c"

void (*tezz_local_listener)(const uint8_t *,unsigned);
void tezz_nic_mac(uint8_t *mac) { memset(mac,0,6); }
int tezz_nic_send(const uint8_t *frame,unsigned size) { return 0; }
static void start(uint64_t expiry, enum Stage stage) {
    stop();
    server.ip=1; server.mask=0xffffff00;
    server.expires=expiry;
    server.paired=stage==INTERACTIVE;
    peer.stage=stage;
    peer.ip=2; peer.connected=1;
    peer.deadline=180000;
}
int main(void) {
    start(900000,INTERACTIVE);
    tezz_ssh_step(180000,1,server.mask);
    assert(!peer.ip && server.paired);
    tezz_ssh_step(900000,1,server.mask);
    assert(!server.expires && !server.paired);
    start(UINT64_MAX,APPROVAL);
    tezz_ssh_step(180000,1,server.mask);
    assert(!peer.ip && server.expires);
    start(UINT64_MAX,INTERACTIVE);
    tezz_ssh_step(86400000,1,server.mask);
    assert(peer.connected && server.paired && peer.stage==INTERACTIVE);
    tezz_ssh_step(86400001,3,server.mask);
    assert(!peer.ip && !server.paired && !server.expires);
    puts("PASS timed SSH, pending timeout, 24h idle dev session and link change");
}
