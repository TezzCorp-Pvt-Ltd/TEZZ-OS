/* Synthetic AP. No hardware, external networks or credentials. */
#include <stdio.h>
#include <assert.h>
#define WIFI_TEST
#include "../drivers/wifi.c"
#include "wifi_sae_vectors.h"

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
    if(op==0x129) {
        const uint8_t *q=p;
        assert(n==36 && number(q+4,4)==1 && !number(q+8,4));
        assert(number(q+28,4)==(time_attempts==1?1000:500) && le(q+34)==0x803);
    }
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
    put32(packet,op==0x18);
    if(op==0x29) {
        bytes=16; memset(packet,0,16);
        put32(packet+8,41+w.time_tries);
    }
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
    if(secure==2) {
        memcpy(beacon+48,sae_ie,sizeof sae_ie);
        beacon_len=48+sizeof sae_ie;
    }
    assert(tezz_station_kind(1)<0 && tezz_station_kind(0)==secure);
    id=0xc9; event=1; bytes=4; put32(packet,0x5494e); step();
    assert(w.phase==REGION && tezz_station_kind(0)<0);
    ack(0xc8);
    assert(tezz_station_kind(0)==secure);
    if(secure) {
        beacon[68]=64;
        assert(tezz_station_kind(0)<0);
        beacon[68]=secure==2?192:0;
        assert(tezz_station_join(0,NULL,0)<0);
    }
    assert(!tezz_station_join(0,(const uint8_t *)"password",secure?8:0));
    for(int i=0;i<(secure==1?64:1);i++) step();
    ack(8); ack(0x28); ack(0x2b); ack(0x1d); ack(0x18); ack(0x29);
    now+=10; step();
    assert(!sent_len && w.phase==PROTECT);
    bytes=24; id=0x2a; event=1; memset(packet,0,24);
    put32(packet+8,7); put32(packet+16,1); put32(packet+20,1); step();
    assert(!sent_len && w.phase==PROTECT);
    if(!secure) {
        put32(packet+8,42); put32(packet+20,0); event=1; step();
        assert(!sent_len && !cmd);
        now+=55; step(); ack(0x29);
        assert(!sent_len && time_attempts==2);
    }
    bytes=24; id=0x2a; event=1; memset(packet,0,24);
    put32(packet+8,w.time_uid); put32(packet+16,1); put32(packet+20,1); step();
    assert(sent_len==(secure==2?128:30) && sent[0]==0xb0);
    if(secure==2) {
        assert(le(sent+24)==3 && le(sent+26)==1 && le(sent+28)==126 && le(sent+30)==19);
        assert(equal(w.sae.pwe+1,h2e_pwe,64));
    }
    complete();
    if(secure==1) {
        id=0x2a; event=1; bytes=24; memset(packet,0,24);
        put32(packet+8,w.time_uid); put32(packet+16,2); put32(packet+20,1); step();
        assert(w.phase==PROTECT && !sent_len);
        ack(0x29);
        memset(packet,0,24); bytes=24; event=1;
        put32(packet+8,w.time_uid); put32(packet+16,1); put32(packet+20,1); step();
        assert(sent_len==30 && sent[0]==0xb0); complete();
    }
    id=0xc0; event=1; bytes=68; put16(packet+22,6); step();
    inject(beacon,beacon_len);
    uint8_t mgmt[128]={0xb0};
    memcpy(mgmt+4,mac,6); memcpy(mgmt+10,ap,6); memcpy(mgmt+16,ap,6);
    if(secure==2) {
        mgmt[24]=3; mgmt[26]=1; mgmt[28]=126; mgmt[30]=19;
        mgmt[28]=76;
        memcpy(mgmt+32,"\xff\x03\x5d\x01\x02",5);
        inject(mgmt,37);
        assert(sent_len==133 && equal(sent+128,mgmt+32,5));
        complete();
        mgmt[28]=126;
        memcpy(mgmt+32,ap_commit,96);
        inject(mgmt,128);
        assert(sent_len==64 && le(sent+26)==2 && equal(sent+32,sta_confirm,32));
        complete();
        mgmt[26]=2; mgmt[28]=0; mgmt[30]=1;
        memcpy(mgmt+32,ap_confirm,32);
        inject(mgmt,64);
        assert(sent_len>=sizeof sae_ie && equal(sent+sent_len-sizeof sae_ie,sae_ie,sizeof sae_ie));
        mgmt[24]=0;
    } else {
        mgmt[26]=2;
        inject(mgmt,30);
    }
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
#ifdef WIFI_DHCP
/* Run the desktop's bare_net DHCP client against a synthetic AP. Exercise
 * the actual station TX queue and RX decapsulation in both directions. */
extern int run_dhcp(void);
static Keys peer_keys;
static unsigned requests;
int tezz_nic_start(void) { return link!=NULL; }
int tezz_nic_link_up(void) { return tezz_station_connected(); }
void tezz_nic_mac(uint8_t *p) { memcpy(p,mac,6); }
int tezz_nic_recv(uint8_t *p,unsigned n) { return link->recv(p,n); }
void tezz_tls_end(void) {}
int tezz_tls_feed(void *a,unsigned b,void *c,unsigned d) { return -1; }
int tezz_tls_output(void *a,unsigned b) { return -1; }
int tezz_tls_closed(void) { return 1; }
int tezz_nic_send(uint8_t *p,unsigned n) {
    assert(!link->send(p,n));
    step();
    assert(sent_len==n+34 && sent[1]==0x41 && ccmp(&peer_keys,sent,24,sent_len,0));
    assert(equal(sent+38,p+12,n-12));
    if((n==42 && be(p+12)==0x0806) || (n==46 && p[23]==17 && be(p+36)==7000)) {
        uint8_t reply[80];
        unsigned len=sent_len;
        memcpy(reply,sent,len);
        complete();
        reply[1]=0x42;
        memcpy(reply+4,mac,6); memcpy(reply+10,ap,6); memcpy(reply+16,ap,6);
        uint8_t *packet=reply+40;
        if(n==42) {
            assert(be(packet+6)==1 && packet[27]==1);
            putbe(packet+6,2);
            memcpy(packet+8,ap,6); memcpy(packet+18,mac,6);
            packet[17]=1; packet[27]=2;
        } else {
            assert(be(packet+26)!=0 && !memcmp(packet+28,"echo",4));
            // Swapping both endpoints preserves the IP and UDP checksums.
            packet[15]=1; packet[19]=2;
            putbe(packet+22,be(packet+20)); putbe(packet+20,7000);
        }
        assert(ccmp(&peer_keys,reply,24,len,1));
        inject(reply,len);
        return 0;
    }
    if(n!=342 || be(p+34)!=68) { complete(); return 0; }
    uint8_t f[376];
    memcpy(f,sent,sizeof f);
    complete();
    f[1]=0x42;
    memcpy(f+4,mac,6); memcpy(f+10,ap,6); memcpy(f+16,ap,6);
    uint8_t *ip=f+40,*udp=ip+20,*boot=udp+8;
    assert(boot[242]==(requests?3:1));
    ip[12]=10; ip[15]=1;
    putbe(ip+10,0);
    unsigned sum=0;
    for(unsigned i=0;i<20;i+=2) sum+=be(ip+i);
    while(sum>>16) sum=(sum&65535)+(sum>>16);
    putbe(ip+10,~sum);
    putbe(udp,67); putbe(udp+2,68); putbe(udp+6,0);
    boot[0]=2; boot[16]=10; boot[19]=2;
    uint8_t opts[]={53,1,2,54,4,10,0,0,1,1,4,255,255,255,0,
                    3,4,10,0,0,1,6,4,10,0,0,1,255};
    if(requests++) opts[2]=5;
    memcpy(boot+240,opts,sizeof opts);
    assert(ccmp(&peer_keys,f,24,sizeof f,1));
    inject(f,sizeof f);
    return 0;
}
static void lease(void) {
    requests=0;
    peer_keys=w.k;
    memset(peer_keys.rx,0,sizeof peer_keys.rx);
    peer_keys.tx=w.k.rx[0][16];
    assert(!run_dhcp() && requests==2);
    puts("Encrypted DHCP, ARP and UDP echo passed");
}
#else
static void lease(void) {}
#endif
/* Synthetic WPA2 GTK exchange for the same IEEE association. */
static const uint8_t psk_group1[]={
    2,3,0,127,2,19,130,0,16,0,0,0,0,0,0,0,
    3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,7,238,42,223,182,170,208,204,192,251,68,241,66,22,240,
    191,0,32,104,28,105,172,1,29,244,79,119,212,244,145,169,
    117,72,29,115,162,181,118,213,106,205,73,44,245,0,80,55,
    80,42,230,
};
static const uint8_t psk_group2[]={
    2,3,0,95,2,3,2,0,0,0,0,0,0,0,0,0,
    3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,231,5,183,40,175,225,155,145,255,76,243,22,101,123,128,
    156,0,0,
};
static void group_test(const uint8_t *group_m1,const uint8_t *group_m2) {
    // A group exchange must be protected. Retransmission must not
    // reinstall an unchanged key or rewind either replay window.
    eapol(group_m1,131);
    assert(!sent_len && !renewals);
    Keys sender=w.k;
    memset(sender.rx,0,sizeof sender.rx);
    sender.tx=w.k.rx[0][16];
    for(int i=0;i<3;i++) {
        uint8_t g[48+131]={8,0x42};
        memcpy(g+4,mac,6); memcpy(g+10,ap,6); memcpy(g+16,ap,6);
        memcpy(g+32,snap,6); putbe(g+38,0x888e);
        memcpy(g+40,group_m1,131);
        if(!i) g[121]^=1;
        assert(ccmp(&sender,g,24,sizeof g,1));
        inject(g,sizeof g);
        if(!i) { assert(!sent_len && !renewals); continue; }
        assert(renewals==1 && w.k.key_index==2 && w.k.gtk[0]=='K');
        assert(sent_len==48+99 && ccmp(&sender,sent,24,sent_len,0));
        assert(equal(sent+40,group_m2,99));
        if(i==2) assert(w.k.rx[1][0]==45);
        w.k.rx[1][0]=45;
        complete();
    }
    puts("Encrypted group-key renewal, MIC and replay checks passed");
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
    lease();
    group_test(psk_group1,psk_group2);
    for(int idle=0;idle<6;idle++) {
        now+=8100; step();
        assert(sent_len==24 && le(sent)==0x148 && equal(sent+4,ap,6));
        complete();
    }
    assert(tezz_station_connected() && probes==6);
    now+=31000;
    assert(tezz_station_step(now)<0);
    assert(tezz_station_retry()==1 && !tezz_station_retry());
    tezz_station_close();
    assert(!link && !w.k.installed && !w.k.tx);
    unsigned saved_nonce=test_nonce;
    now+=500;
    tezz_station_open(now);
    assert(tezz_station_rejoin(1) && w.phase==DERIVE && !link);
    assert(!retry_ap.expires && w.k.round==8192 && !w.k.installed);
    step();
    assert(w.phase==PHY && w.reconnect_valid && cmd==0x108);
    cmd=0; /* Discard the mock request on radio shutdown. */
    tezz_station_forget();
    assert(!w.reconnect_valid && !retry_ap.expires);
    tezz_station_close();
    assert(test_nonce==saved_nonce+1);
    test_nonce=saved_nonce; /* Preserve the independent SAE fixture sequence. */
    puts("PASS one-shot WPA2 reconnect, fresh handshake required");
    associate(2);
    eapol(sae_m1,sizeof sae_m1);
    assert(sent_len==32+sizeof sae_m2 && equal(sent+32,sae_m2,sizeof sae_m2));
    complete();
    eapol(sae_m3,sizeof sae_m3);
    assert(!link && sent_len==32+sizeof sae_m4 && equal(sent+32,sae_m4,sizeof sae_m4));
    /* No DHCP before firmware reports delivery of the final key frame. */
    sent_len=0; id=0x1c; event=1; bytes=40;
    packet[0]=1; packet[36]=0x83; step();
    assert(!link && !tezz_station_connected());
    eapol(sae_m3,sizeof sae_m3);
    assert(sent_len==32+sizeof sae_m4 && equal(sent+32,sae_m4,sizeof sae_m4));
    complete();
    assert(link && w.k.installed && w.k.igtk_id==4);
    inject(sa_query,sizeof sa_query);
    assert(sent_len==44 && sent[0]==0xd0 && sent[1]==64);
    complete();
    inject(sa_query,sizeof sa_query);
    assert(!sent_len);
    inject(sae_inbound,sizeof sae_inbound);
    assert(link->recv(eth,64)==64);
    lease();
    group_test(group_m1,group_m2);
    inject(signed_disconnect,26);
    assert(tezz_station_connected());
    uint8_t bad[sizeof signed_disconnect];
    memcpy(bad,signed_disconnect,sizeof bad); bad[30]^=1;
    inject(bad,sizeof bad);
    assert(tezz_station_connected() && !w.k.ipn);
    memcpy(bad,signed_disconnect,sizeof bad);
    receive(bad,sizeof bad);
    assert(w.phase==FAILED && w.k.ipn==1);
    tezz_station_close();
    Sae s={0};
    assert(sae_prepare(&s,mac,ap,(const uint8_t *)"IEEE",4,(const uint8_t *)"password",8,0));
    assert(equal(s.pwe+1,legacy_pwe,64));
    assert(!sae_peer(&s,s.local,w.k.pmk));
    assert(!sae_peer(&s,(uint8_t[96]){[31]=5},w.k.pmk));
    /* A valid peer commit alone cannot authenticate a different password. */
    assert(sae_peer(&s,ap_commit,w.k.pmk));
    w.phase=AUTH; w.sae=s; w.sae.confirm=1;
    uint8_t wrong[64]={0};
    wrong[26]=2; wrong[30]=1;
    memcpy(wrong+32,ap_confirm,32);
    sae_receive(wrong,sizeof wrong);
    assert(w.phase==FAILED && !link && !sent_len);
    tezz_station_close();
    uint8_t mixed[26];
    memcpy(mixed,rsn_ie,20); mixed[14]=2;
    memcpy(mixed+20,sae_ie+16,6);
    assert(security(mixed+2,24)==2);
    mixed[24]=0;
    assert(security(mixed+2,24)<0);
    tezz_station_open(now);
    assert(!protect());
    for(int i=1;i<=3;i++) {
        ack(0x29);
        now+=751;
        if(i==3) assert(tezz_station_step(now)<0);
        else { step(); now+=101; step(); }
        assert(!link && !sent_len);
    }
    assert(time_attempts==3 && w.phase==FAILED);
    tezz_station_close();
    puts("Intel station / channel grants, open, WPA2, WPA3 SAE, PMF, CCMP, replay and link loss passed");
}
