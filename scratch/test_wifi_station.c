/* Synthetic AP. No hardware, external networks or credentials. */
#include <stdio.h>
#include <assert.h>
#define WIFI_TEST
#include "../drivers/wifi.c"

static const uint8_t mac[]={2,0,0,0,0,1}, ap[]={2,0,0,0,0,2};
static uint8_t beacon[96], packet[1600], sent[1600];
static unsigned beacon_len, bytes, cmd, event, id, seq, sent_len;
static int64_t now;
static int64_t notice;
int64_t iwl_service__region_notice(const void *p,int64_t n) {
    if(n!=4) return -1;
    notice=number(p,3);
    return 0;
}
int64_t iwl_service__region_request(void) { int64_t v=notice; notice=0; return v; }
int64_t iwl_service__region_reply(const void *p,int64_t n) { return n!=4 || number(p,4)!=0; }
static const TezzUsbEther *link;
int64_t iwl_scan__join_channel(int64_t i) { return i?0:6; }
int64_t iwl_scan__beacon_size(int64_t i) { return i?0:beacon_len; }
const uint8_t *iwl_scan__beacon(int64_t i) { return i?NULL:beacon; }
const uint8_t *iwl_scan__local_mac(void) { return mac; }
int64_t iwl_scan__tx_chains(void) { return 3; }
int64_t iwl_scan__rx_chains(void) { return 3; }
int64_t iwl_transport__poll(int64_t t) { assert(t==now); int ev=event; event=0; return ev; }
int64_t iwl_transport__opcode(void) { return id; }
int64_t iwl_transport__last_sequence(void) { return seq; }
int64_t iwl_transport__length(void) { return bytes; }
uint8_t *iwl_transport__packet(void) { return packet; }
const char *iwl_transport__status(void) { return "mock failure"; }
int64_t iwl_transport__send(int64_t t,int64_t op,const void *p,int64_t n) {
    assert(!cmd && t==now && p && n>0);
    cmd=op;
    if(op==0x128) assert(n==148);
    if(op==0x1c8) assert(n==28 && number(p,4)==0x5494e);
    return 0;
}
int64_t iwl_transport__frame_queue(void) { return 0; }
int64_t iwl_transport__frame(int64_t i,const void *p,int64_t n,int64_t r) {
    assert(!sent_len && n<=1600 && r==0x420a);
    memcpy(sent,p,n); sent_len=n; seq=0x500|i;
    return 0;
}
int64_t tezz_net_request(int64_t action) { assert(action==1 && link); return 0; }
void tezz_nic_wifi(const TezzUsbEther *adapter) { link=adapter; }
static void step(void) { assert(tezz_station_step(++now)==0); }
static void ack(unsigned op) {
    if(cmd!=(op|0x100)) fprintf(stderr,"phase %d expected %x received %x\n",w.phase,op,cmd);
    assert(cmd==(op|0x100));
    cmd=0;
    event=2; bytes=4;
    put32(packet,op==0x18 || op==0x29);
    step();
}
static void complete(void) {
    assert(sent_len);
    sent_len=0;
    id=0x1c; event=1; bytes=40;
    packet[0]=packet[36]=1;
    step();
}
static void inject(const uint8_t *p,unsigned n) {
    id=0xc1; event=1; bytes=n+8;
    put16(packet,n);
    memcpy(packet+4,p,n);
    put32(packet+4+n,3);
    step();
}
static void associate(int secure) {
    tezz_station_open(now);
    beacon[0]=0x80; memset(beacon+4,255,6);
    memcpy(beacon+10,ap,6); memcpy(beacon+16,ap,6);
    beacon[32]=100; beacon[34]=secure?17:1;
    memcpy(beacon+36,"\x00\x04IEEE\x05\x04\x00\x01\x00\x00",12);
    memcpy(beacon+48,rsn_ie,sizeof rsn_ie);
    beacon_len=48+(secure?sizeof rsn_ie:0);
    assert(tezz_station_kind(1)<0 && tezz_station_kind(0)==secure);
    id=0xc9; event=1; bytes=4; put32(packet,0x5494e); step();
    assert(w.phase==REGION && tezz_station_kind(0)<0);
    ack(0xc8);
    assert(tezz_station_kind(0)==secure);
    if(secure) {
        beacon[68]=64;
        assert(tezz_station_kind(0)<0);
        beacon[68]=0;
        assert(tezz_station_join(0,NULL,0)<0);
    }
    assert(!tezz_station_join(0,(const uint8_t *)"password",secure?8:0));
    for(int i=0;i<(secure?64:1);i++) step();
    ack(8); ack(0x28); ack(0x2b); ack(0x1d); ack(0x18); ack(0x29);
    now+=10; step();
    assert(sent_len==30 && sent[0]==0xb0); complete();
    id=0xc0; event=1; bytes=68; put16(packet+22,6); step();
    inject(beacon,beacon_len);
    uint8_t mgmt[30]={0xb0};
    memcpy(mgmt+4,mac,6); memcpy(mgmt+10,ap,6); memcpy(mgmt+16,ap,6);
    mgmt[26]=2;
    inject(mgmt,30);
    assert(sent_len>30 && !sent[0]); complete();
    mgmt[0]=0x10; mgmt[26]=0; mgmt[28]=7;
    inject(mgmt,30);
    ack(0x18); ack(0x28); ack(0x2c);
    assert((link!=NULL)==!secure);
}
/* Independent test vectors generated with hashlib, RFC 3394 key wrap
 * and AESCCM. AP nonce is 33..64, GTK is 16 bytes of 0x55. */
static const uint8_t m1[]={
    2,3,0,95,2,0,138,0,16,0,0,0,0,0,0,0,
    1,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,
    48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,
    64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,
};
static const uint8_t mic2[]={
    211,146,110,86,14,111,84,164,224,248,136,40,190,169,17,25,
};
static const uint8_t m3[]={
    2,3,0,151,2,19,202,0,16,0,0,0,0,0,0,0,
    2,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,
    48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,
    64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,235,199,206,115,39,36,68,77,188,193,186,210,131,232,178,
    225,0,56,36,65,42,103,213,160,235,111,157,219,159,137,160,
    11,1,109,19,199,37,186,204,11,119,135,58,199,132,167,239,
    212,190,212,253,127,133,197,2,5,113,95,148,111,109,102,46,
    132,198,186,224,59,143,218,213,86,241,130,
};
static const uint8_t mic4[]={
    232,230,220,88,235,205,143,228,44,17,225,153,4,134,201,157,
};
static const uint8_t encrypted[]={
    8,65,0,0,2,0,0,0,0,2,2,0,0,0,0,1,
    2,0,0,0,0,2,0,0,1,0,0,32,0,0,0,0,
    149,40,128,46,235,6,38,143,245,91,104,135,205,144,8,246,
    173,103,34,73,15,12,152,46,38,16,150,148,1,107,112,15,
    209,111,46,57,104,0,53,90,160,212,115,151,247,194,209,163,
    100,196,218,38,135,39,103,221,133,134,168,136,0,37,92,47,
    173,36,
};
static const uint8_t inbound[]={
    8,66,0,0,2,0,0,0,0,1,2,0,0,0,0,2,
    2,0,0,0,0,2,0,0,1,0,0,32,0,0,0,0,
    63,170,167,198,0,255,254,229,239,87,154,174,176,230,232,24,
    129,226,240,191,78,41,105,132,206,221,242,112,163,184,208,242,
    55,194,202,18,125,227,136,10,99,168,150,230,110,118,11,71,
    128,21,71,135,45,102,166,2,205,60,46,217,212,37,97,46,
    213,14,
};
static void eapol(const uint8_t *p,unsigned n) {
    uint8_t f[256]={8,2};
    memcpy(f+4,mac,6); memcpy(f+10,ap,6); memcpy(f+16,ap,6);
    memcpy(f+24,snap,6); putbe(f+30,0x888e); memcpy(f+32,p,n);
    inject(f,32+n);
}
int main(void) {
    associate(0);
    assert(link && tezz_station_connected());
    tezz_station_close();
    assert(!link);
    associate(1);
    eapol(m1,sizeof m1);
    assert(sent_len==153 && equal(sent+113,mic2,16));
    complete();
    uint8_t corrupt[sizeof m3];
    memcpy(corrupt,m3,sizeof m3); corrupt[81]^=1;
    eapol(corrupt,sizeof corrupt);
    assert(!link && !w.k.installed && !sent_len);
    eapol(m3,sizeof m3);
    assert(!link && sent_len==131 && equal(sent+113,mic4,16));
    complete();
    assert(link && tezz_station_connected());
    uint8_t eth[64]={0};
    memcpy(eth,ap,6); memcpy(eth+6,mac,6); eth[12]=8;
    assert(!link->send(eth,64)); step();
    assert(sent_len==sizeof encrypted && equal(sent,encrypted,sent_len));
    complete();
    eapol(m3,sizeof m3);
    assert(w.k.tx==1); complete();
    inject(inbound,sizeof inbound);
    assert(link->recv(eth,64)==64 && equal(eth,mac,6) && equal(eth+6,ap,6));
    inject(inbound,sizeof inbound);
    assert(!link->recv(eth,64));
    now+=16000;
    assert(tezz_station_step(now)<0);
    tezz_station_close();
    assert(!link && !w.k.installed && !w.k.tx);
    puts("Intel station / open and WPA2 association, handshake, CCMP, replay, link loss passed");
}
