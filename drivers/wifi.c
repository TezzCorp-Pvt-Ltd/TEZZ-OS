/* Intel 8265 API 36 infrastructure station. Called only from the desktop
 * service thread. TezzNative owns PCI, command DMA and the RX cursor. */
#include <stdint.h>
#include <string.h>
#include "usb_ether.h"
#include "wifi_rsn.h"
#ifdef WIFI_TEST
#define ABI
#else
#define ABI __attribute__((ms_abi))
#endif
extern int64_t ABI iwl_scan__join_channel(int64_t), ABI iwl_scan__beacon_size(int64_t);
extern const uint8_t *ABI iwl_scan__beacon(int64_t), *ABI iwl_scan__local_mac(void);
extern int64_t ABI iwl_scan__tx_chains(void), ABI iwl_scan__rx_chains(void);
extern int64_t ABI iwl_service__region_notice(const void *,int64_t);
extern int64_t ABI iwl_service__region_request(void);
extern int64_t ABI iwl_service__region_reply(const void *,int64_t);
extern int64_t ABI iwl_transport__poll(int64_t), ABI iwl_transport__opcode(void);
extern int64_t ABI iwl_transport__last_sequence(void), ABI iwl_transport__length(void);
extern uint8_t *ABI iwl_transport__packet(void);
extern const char *ABI iwl_transport__status(void);
extern int64_t ABI iwl_transport__send(int64_t,int64_t,const void *,int64_t);
extern int64_t ABI iwl_transport__frame_queue(void), ABI iwl_transport__frame(int64_t,const void *,int64_t,int64_t);
extern int64_t ABI tezz_net_request(int64_t);
extern void tezz_nic_wifi(const TezzUsbEther *);

typedef struct {
    uint8_t ap[6], ssid[32], rsn[257], rsnxe[18];
    unsigned kind, h2e, xe_len;
    unsigned channel, ssid_len, rsn_len, interval, caps;
} Target;

typedef struct { unsigned n; uint8_t data[1600]; } Frame;
enum Phase { OFF, SELECT, DERIVE, PHY, MAC, BIND, QUEUE, ADD, PROTECT,
             AUTH, ASSOC, UPDATE, SYNC, QUOTA, KEYS, ONLINE, FAILED, REGION };
static struct {
    enum Phase phase;
    Target b;
    Keys k;
    Sae sae;
    enum Phase resume;
    uint64_t now, deadline, tx_timeout, last_rx, last_ack, probe_at, retry, tsf;
    uint8_t reconnect_key[32];
    unsigned reconnect_valid,lost;
    unsigned time_uid, time_tries, time_wait;
    uint64_t time_limit;
    unsigned gp, beacon_gp, dtim, count, aid, channel, rate, index, tries;
    unsigned configured, sent4, busy, seq, pending, head, tail, rx_head, rx_tail;
    Frame tx[16], rx[16];
} w;
/* One short-lived retry on link silence. A new association must still
 * complete the four-way handshake and DHCP. No credential is serialized. */
static struct { Target b; uint8_t key[32]; int64_t expires; } retry_ap;
int64_t ABI tezz_station_forget(void) {
    erase(&retry_ap,sizeof retry_ap);
    erase(w.reconnect_key,sizeof w.reconnect_key);
    w.reconnect_valid=0;
    return 0;
}
int64_t ABI tezz_station_retry(void) {
    if(!w.lost || !w.reconnect_valid || !w.k.installed || w.b.kind!=1) return 0;
    retry_ap.b=w.b;
    memcpy(retry_ap.key,w.reconnect_key,32);
    retry_ap.expires=w.now+30000;
    w.lost=0;
    return 1;
}
static const char *message;
static uint32_t generation;
static unsigned disconnect_reason, probes, renewals;
static unsigned last_cmd, last_rx, tx_status, time_reply, time_action, time_status, time_attempts, time_size;
int64_t ABI tezz_station_generation(void) { return generation; }
int64_t ABI tezz_station_info(int64_t field) {
    if(field==0) return last_cmd;
    if(field==1) return last_rx;
    if(field==2) return tx_status;
    if(field==4) return time_reply;
    if(field==5) return time_action;
    if(field==6) return time_status;
    if(field==7) return time_attempts;
    if(field==8) return time_size;
    if(field==9) return disconnect_reason;
    if(field==10) return probes;
    if(field==11) return renewals;
    return w.index;
}
static const uint8_t snap[]={170,170,3,0,0,0};
static int net_send(const uint8_t *,unsigned);
static int net_recv(uint8_t *,unsigned);
static TezzUsbEther nic={{0},0x8086,0x24fd,net_send,net_recv,0};

static int fail(const char *s) {
    message=s;
    w.phase=FAILED;
    return -1;
}
int64_t ABI tezz_station_close(void) {
    if(w.phase!=OFF) tezz_nic_wifi(NULL);
    erase(&w,sizeof w);
    return 0;
}
int64_t ABI tezz_station_open(int64_t now) {
    tezz_station_close();
    w.now=now;
    generation++;
    disconnect_reason=probes=renewals=0;
    last_cmd=last_rx=tx_status=time_reply=time_action=time_status=time_attempts=time_size=0;
    w.deadline=now+180000;
    w.phase=SELECT;
    message="Scan complete / select a network";
    return 0;
}
const char *ABI tezz_station_status(void) { return message; }
int64_t ABI tezz_station_state(void) { return w.phase; }
int64_t tezz_station_online(void) { return w.phase==ONLINE; }
int64_t ABI tezz_station_connected(void) { return tezz_station_online(); }

static int switching(const uint8_t *ie,unsigned channel) {
    // CSA and extended CSA carry the new channel just before the count.
    if(!((ie[0]==37 && ie[1]==3) || (ie[0]==60 && ie[1]==4))) return 0;
    return ie[ie[1]] && ie[ie[1]]!=channel;
}
/* Select by BSSID and original SSID bytes, never the display string. */
static int target(int64_t index,Target *b) {
    const uint8_t *f=iwl_scan__beacon(index);
    unsigned n=iwl_scan__beacon_size(index);
    b->channel=iwl_scan__join_channel(index);
    if(!b->channel || !f || n<38 || n>2304 || !equal(f+10,f+16,6)) return -1;
    memcpy(b->ap,f+16,6);
    b->interval=le(f+32);
    b->caps=le(f+34);
    if(!(b->caps&1) || (b->caps&2) || b->interval<10 || b->interval>1000) return -1;
    for(unsigned i=36;i<n;) {
        if(i+2>n) return -1;
        unsigned len=f[i+1];
        if(i+2+len>n) return -1;
        if(f[i]==0) {
            if(!len || len>32 || b->ssid_len) return -1;
            memcpy(b->ssid,f+i+2,len);
            b->ssid_len=len;
        } else if(f[i]==48) {
            int kind=security(f+i+2,len);
            if(b->rsn_len || kind<0) return -1;
            b->kind=kind;
            memcpy(b->rsn,f+i,len+2);
            b->rsn_len=len+2;
        } else if(f[i]==244) {
            if(!len || len!=(f[i+2]&15)+1 || b->xe_len) return -1;
            b->xe_len=len+2;
            b->h2e=!!(f[i+2]&32);
            memcpy(b->rsnxe,f+i,b->xe_len);
        } else if(f[i]==3 && len==1 && f[i+2]!=b->channel) return -1;
        else if(switching(f+i,b->channel)) return -1;
        i+=len+2;
    }
    if(!b->ssid_len || !!(b->caps&16)!=!!b->rsn_len) return -1;
    return b->kind;
}
int64_t ABI tezz_station_kind(int64_t index) {
    Target b={0};
    return w.phase==SELECT?target(index,&b):-1;
}
static int start_join(int64_t index,const uint8_t *pass,int64_t len,const uint8_t *key) {
    Target b={0};
    int kind=target(index,&b);
    if(w.phase!=SELECT || kind<0 || !iwl_scan__local_mac()) return -1;
    if(kind) {
        if(key ? kind!=1 : (!pass || len<(kind==2?1:8) || len>63)) return -1;
        if(!nonce(w.k.snonce)) return -1;
        if(key) {
            memcpy(w.k.pmk,key,32);
            w.k.round=8192;
        } else if(kind==2) {
            if(!sae_prepare(&w.sae,iwl_scan__local_mac(),b.ap,b.ssid,b.ssid_len,pass,len,b.h2e)) {
                erase(&w.k,sizeof w.k);
                return -1;
            }
            w.k.sae=1;
            w.k.h2e=b.h2e;
            w.k.xe_len=b.xe_len;
            memcpy(w.k.rsnxe,b.rsnxe,b.xe_len);
        } else br_hmac_key_init(&w.k.prf,&br_sha1_vtable,pass,len);
    } else if(len) return -1;
    w.b=b;
    w.index=index;
    memcpy(nic.mac,iwl_scan__local_mac(),6);
    w.rate=((iwl_scan__tx_chains()&1)?1:2)<<14;
    w.rate|=b.channel>14?13:0x20a; /* 6 Mbps OFDM or 1 Mbps CCK */
    w.phase=DERIVE;
    w.deadline=w.now+15000;
    message="Preparing Wi-Fi association";
    return 0;
}
int64_t ABI tezz_station_join(int64_t index,const uint8_t *pass,int64_t len) {
    if(w.phase!=SELECT) return -1;
    tezz_station_forget();
    return start_join(index,pass,len,NULL);
}
int64_t ABI tezz_station_rejoin(int64_t count) {
    int joined=0;
    if(w.phase==SELECT && retry_ap.expires>(int64_t)w.now){
        const Target *a=&retry_ap.b;
        for(int i=0;i<count && i<64;i++){
            Target b={0};
            if(target(i,&b)!=1 || b.ssid_len!=a->ssid_len || b.rsn_len!=a->rsn_len ||
               !equal(b.ap,a->ap,6) || !equal(b.ssid,a->ssid,b.ssid_len) ||
               !equal(b.rsn,a->rsn,b.rsn_len)) continue;
            joined=start_join(i,NULL,0,retry_ap.key)==0;
            if(joined) message="Reconnecting to Wi-Fi";
            break;
        }
    }
    erase(&retry_ap,sizeof retry_ap);
    return joined;
}
static int command(enum Phase phase,unsigned opcode,uint8_t *p,unsigned n) {
    w.phase=phase;
    last_cmd=opcode|0x100;
    if(iwl_transport__send(w.now,opcode|0x100,p,n)) return fail(iwl_transport__status());
    return 0;
}
/* MAC_CONTEXT v3. Use legacy 20 MHz, no aggregation or power saving.
 * CCMP is performed here so both unicast and group decryption stay off. */
static int mac_context(int assoc) {
    uint8_t p[148]={0};
    put32(p+4,assoc?2:1); put32(p+8,5);
    memcpy(p+16,nic.mac,6); memcpy(p+24,w.b.ap,6);
    put32(p+32,w.b.channel>14?0:15); put32(p+36,0x15);
    if(w.b.caps&32) put32(p+44,32);
    if(w.b.caps&1024) put32(p+48,16);
    put32(p+52,0x5c);
    for(unsigned i=0;i<4;i++) {
        uint8_t *ac=p+60+8*i;
        put16(ac,15); put16(ac+2,1023); ac[4]=3; ac[5]=1u<<i;
    }
    if(assoc) {
        unsigned bi=w.b.interval, dt=bi*w.dtim;
        uint32_t offset=w.count*bi*1024;
        uint64_t tsf=w.tsf+offset;
        put32(p+100,1); put32(p+104,w.beacon_gp+offset);
        put32(p+108,tsf); put32(p+112,tsf>>32);
        put32(p+116,bi);
        put32(p+124,dt);
        put32(p+132,10); put32(p+136,w.aid); put32(p+140,w.beacon_gp);
    }
    return command(assoc?SYNC:MAC,0x28,p,sizeof p);
}
static int station(int update) {
    uint8_t p[48]={0};
    put16(p+2,65535);
    if(update) { p[0]=1; p[17]=0x82; put16(p+36,w.aid); }
    else memcpy(p+8,w.b.ap,6);
    put32(p+24,0x3c000000);
    put32(p+40,1<<5);
    return command(update?UPDATE:ADD,0x18,p,sizeof p);
}
static void authorize(void) {
    if(!w.configured || (w.b.rsn_len && !w.sent4) || w.phase==ONLINE) return;
    w.phase=ONLINE;
    w.last_ack=w.last_rx=w.now;
    w.probe_at=w.now+8000;
    message="Wi-Fi associated";
    tezz_nic_wifi(&nic);
    if(tezz_net_request(1)<0) fail("Could not start DHCP");
}
/* A late MCC notification may arrive while the chooser is visible.
 * Suspend selection until the firmware confirms its new channel map. */
static int refresh_region(void) {
    unsigned mcc=iwl_service__region_request();
    if(mcc) {
        uint8_t p[28]={0};
        put32(p,mcc);
        message="Updating Wi-Fi channels";
        return command(REGION,0xc8,p,sizeof p);
    }
    w.phase=SELECT;
    message="Scan complete / select a network";
    return 0;
}
/* TIME_EVENT_CMD v2 reserves a station association window. Firmware
 * returns the event UID first, then sends TIME_EVENT_NOTIFICATION with
 * the actual scheduling decision. Never transmit on the reply alone. */
static int protect(void) {
    uint8_t p[36]={0};
    if(w.time_tries>=3) return fail("Intel did not grant channel time");
    time_attempts=++w.time_tries;
    put32(p+4,1);                  /* ADD, MAC 0, aggressive association */
    put32(p+16,500); put32(p+24,1);
    put32(p+28,w.time_tries==1?1000:500);
    p[32]=1;
    put16(p+34,0x803);             /* immediate, notify start and end */
    w.time_wait=0;
    message="Reserving Wi-Fi channel";
    return command(PROTECT,0x29,p,sizeof p);
}
static int defer_event(void) {
    if(w.time_tries>=3) return fail("No Intel channel start after 3 attempts");
    w.time_wait=2;
    w.time_limit=w.now+50*w.time_tries;
    message="Retrying Wi-Fi channel reservation";
    return 0;
}
static int time_event(const uint8_t *p,unsigned n) {
    int active=w.phase==AUTH || w.phase==ASSOC;
    if(!active && (w.phase!=PROTECT || w.time_wait!=1)) return 0;
    if(n!=24) return fail("Invalid Intel channel notification");
    if(number(p+8,4)!=w.time_uid || number(p+12,4)!=0) return 0;
    time_action=number(p+16,4);
    time_status=number(p+20,4);
    if(active) {
        if(time_action&2) {
            w.resume=w.phase;
            return protect();
        }
        return 0;
    }
    if(!time_status || (time_action&2)) return defer_event();
    if(!(time_action&1)) return 0;
    w.time_wait=0;
    /* Also stop retries if an END notification is lost. Leave margin
     * for a desktop turn and the scheduler's TU-to-ms conversion. */
    w.time_limit=w.now+(w.time_tries==1?980:480);
    w.phase=w.resume?w.resume:AUTH;
    w.retry=w.now;
    if(w.phase==ASSOC) message="Associating with access point";
    else message=w.k.sae?"WPA3 authentication":"Authenticating with access point";
    return 0;
}
static int reply(const uint8_t *r,unsigned n) {
    uint8_t p[64]={0};
    switch(w.phase) {
    case REGION:
        if(iwl_service__region_reply(r,n)) return fail("Intel rejected channel profile");
        return refresh_region();
    case PHY: return mac_context(0);
    case MAC:
        put32(p+4,1); put32(p+12,UINT32_MAX); put32(p+16,UINT32_MAX);
        return command(BIND,0x2b,p,24);
    case BIND:
        if(n<4 || number(r,4)) return fail("Wi-Fi binding rejected");
        if(iwl_transport__frame_queue()<0) return fail("Wi-Fi queue unavailable");
        p[3]=5; p[4]=1; p[6]=1; p[7]=64;
        return command(QUEUE,0x1d,p,12);
    case QUEUE: return station(0);
    case ADD:
        if(n<4 || r[0]!=1) return fail("Intel AP station rejected");
        return protect();
    case PROTECT:
        time_size=n;
        time_reply=n>=4?number(r,4):0;
        if(n!=16 || number(r+4,4)!=0 || number(r+12,4)!=0)
            return fail("Invalid Intel channel reservation reply");
        w.time_uid=number(r+8,4);
        w.time_wait=1;
        w.time_limit=w.now+750;
        message="Waiting for Intel channel start";
        return 0;
    case UPDATE:
        if(n<4 || r[0]!=1) return fail("Intel association rejected");
        w.phase=SYNC;
        return w.dtim?mac_context(1):0;
    case SYNC:
        put32(p+4,128);
        for(unsigned i=16;i<64;i+=16) put32(p+i,UINT32_MAX);
        return command(QUOTA,0x2c,p,64);
    case QUOTA:
        w.configured=1;
        w.phase=KEYS;
        message="Waiting for Wi-Fi key exchange";
        authorize();
        return 0;
    default: return fail("Unexpected Intel station response");
    }
}
static Frame *reserve(void) {
    if(w.tail-w.head>=16) return NULL;
    Frame *f=&w.tx[w.tail%16];
    memset(f,0,sizeof *f);
    memcpy(f->data+4,w.b.ap,6);
    memcpy(f->data+10,nic.mac,6);
    return f;
}
static int management(void) {
    Frame *q=reserve();
    if(!q) return -1;
    uint8_t *f=q->data;
    memcpy(f+16,w.b.ap,6);
    if(w.phase==AUTH && w.k.sae) {
        Sae *s=&w.sae;
        f[0]=0xb0;
        put16(f+24,3);
        if(s->confirm) {
            put16(f+26,2);
            put16(f+30,w.tries+1);
            sae_confirm(s,w.tries+1,1,f+32);
            q->n=64;
        } else {
            put16(f+26,1);
            put16(f+28,w.k.h2e?126:0);
            put16(f+30,19);
            memcpy(f+32+(w.k.h2e?96:0),s->token,s->token_len);
            memcpy(f+32+(w.k.h2e?0:s->token_len),s->local,96);
            q->n=128+s->token_len;
        }
    } else if(w.phase==AUTH) { f[0]=0xb0; put16(f+26,1); q->n=30; }
    else {
        put16(f+24,w.b.caps&0x431);
        put16(f+26,10);
        f[29]=w.b.ssid_len;
        memcpy(f+30,w.b.ssid,w.b.ssid_len);
        unsigned pos=30+w.b.ssid_len;
        const uint8_t rates[]={0x82,0x84,0x8b,0x96,12,18,24,36,48,72,96,108};
        f[pos++]=1; f[pos++]=8;
        memcpy(f+pos,rates+(w.b.channel>14?4:0),8); pos+=8;
        if(w.b.channel<=14) { f[pos++]=50; f[pos++]=4; memcpy(f+pos,rates+8,4); pos+=4; }
        if(w.b.rsn_len) {
            unsigned len=w.k.sae?28+3*w.k.h2e:sizeof rsn_ie;
            memcpy(f+pos,w.k.sae?sae_ie:rsn_ie,len);
            pos+=len;
        }
        q->n=pos;
    }
    w.tail++;
    w.retry=w.now+400;
    w.tries++;
    return 0;
}
static int data(const uint8_t *dest,const uint8_t *payload,unsigned bytes,int secure,unsigned key_msg) {
    Frame *q=reserve();
    if(!q || bytes>1502) return -1;
    uint8_t *f=q->data;
    put16(f,secure?0x4108:0x108);
    memcpy(f+16,dest,6);
    uint8_t *s=f+24+(secure?8:0);
    memcpy(s,snap,6);
    memcpy(s+6,payload,bytes);
    q->n=30+bytes+(secure?16:0);
    if(secure && !ccmp(&w.k,f,24,q->n,1)) return -1;
    if(key_msg==4 && w.phase!=ONLINE) w.pending=w.tail+1;
    w.tail++;
    return 0;
}
static int net_send(const uint8_t *frame,unsigned n) {
    if(w.phase!=ONLINE || n<14 || n>1514 || !equal(frame+6,nic.mac,6) || be(frame+12)==0x888e) return -1;
    return data(frame,frame+12,n-12,w.b.rsn_len!=0,0);
}
static int net_recv(uint8_t *p,unsigned cap) {
    if(w.phase!=ONLINE || w.rx_head==w.rx_tail) return 0;
    Frame *q=&w.rx[w.rx_head++%16];
    if(q->n>cap) return 0;
    memcpy(p,q->data,q->n);
    return q->n;
}
static void sae_receive(const uint8_t *f,unsigned n) {
    Sae *s=&w.sae;
    unsigned seq=le(f+26),status=le(f+28);
    if(seq==1 && !s->confirm) {
        if(status==76) {
            if(n<=32 || le(f+30)!=19 || n-32>sizeof s->token || ++s->challenges>2 ||
               (w.k.h2e && (n<=35 || f[32]!=255 || f[33]!=n-34 || f[34]!=93))) {
                fail("Invalid SAE token challenge");
                return;
            }
            s->token_len=n-32;
            memcpy(s->token,f+32,s->token_len);
        } else {
            if(status!=(w.k.h2e?126:0) || n!=128 || le(f+30)!=19 ||
               !sae_peer(s,f+32,w.k.pmk)) {
                fail("WPA3 SAE commit rejected");
                return;
            }
            s->confirm=1;
            message="Verifying WPA3 password";
        }
    } else if(seq==2 && s->confirm) {
        uint8_t check[32];
        if(n!=64 || status) { fail("WPA3 confirmation rejected"); return; }
        sae_confirm(s,le(f+30),0,check);
        int ok=equal(check,f+32,32);
        erase(check,sizeof check);
        erase(s,sizeof *s);
        if(!ok) { fail("WPA3 failed / check password"); return; }
        w.phase=ASSOC;
        message="Associating with access point";
    } else return;
    w.tries=0;
    w.retry=w.now;
}

/* Validate the trailing MMIE before advancing the group replay counter. */
static int bip(const uint8_t *f,unsigned n) {
    if(n<44 || n>2304 || (f[1]&64)) return 0;
    const uint8_t *m=f+n-18;
    uint64_t ipn=number(m+4,6);
    if(m[0]!=76 || m[1]!=16 || le(m+2)!=w.k.igtk_id || ipn<=w.k.ipn) return 0;
    uint8_t buf[2304], tag[16];
    buf[0]=f[0]; buf[1]=f[1]&0xc7;
    memcpy(buf+2,f+4,18);
    memcpy(buf+20,f+24,n-24);
    memset(buf+n-12,0,8);
    cmac(w.k.igtk,buf,n-4,tag);
    if(!equal(tag,m+10,8)) return 0;
    w.k.ipn=ipn;
    return 1;
}
static void protected_management(uint8_t *f,unsigned n) {
    if(!w.k.installed || (f[1]&3) || !equal(f+16,w.b.ap,6)) return;
    if(f[4]&1) {
        if(f[0]==0xd0 || !bip(f,n)) return;
    } else if(!(f[1]&64) || n<42 || !ccmp(&w.k,f,24,n,0)) return;
    if(f[0]!=0xd0) {
        disconnect_reason=le(f+((f[4]&1)?24:32));
        fail("Disconnected by access point");
        return;
    }
    if(n!=44 || f[32]!=8 || f[33]) return;
    Frame *q=reserve();
    if(!q) return;
    uint8_t *r=q->data;
    r[0]=0xd0; r[1]=64;
    memcpy(r+16,w.b.ap,6);
    memcpy(r+32,f+32,4);
    r[33]=1;
    q->n=44;
    if(ccmp(&w.k,r,24,q->n,1)) w.tail++;
}
static void receive(uint8_t *f,unsigned n) {
    if(w.phase<AUTH || n<24 || w.channel!=w.b.channel || !equal(f+10,w.b.ap,6) ||
       (f[1]&4) || (f[22]&15) || (!(f[4]&1) && !equal(f+4,nic.mac,6))) return;
    if(w.k.sae && (f[0]==0xa0 || f[0]==0xc0 || f[0]==0xd0)) {
        protected_management(f,n);
        return;
    }
    if(!(f[1]&0x43) && equal(f+16,w.b.ap,6)) {
        if(f[0]==0x80 && n>=36 && le(f+32)==w.b.interval) {
            for(unsigned i=36;i+2<=n;) {
                unsigned len=f[i+1];
                if(i+2+len>n) return;
                if(switching(f+i,w.b.channel)) { fail("AP changing channel / rescan"); return; }
                if(f[i]==5 && len>=4 && f[i+3] && f[i+2]<f[i+3]) {
                    int first=!w.dtim;
                    w.count=f[i+2]; w.dtim=f[i+3]; w.tsf=number(f+24,8); w.beacon_gp=w.gp;
                    if(first && w.phase==SYNC) mac_context(1);
                }
                i+=len+2;
            }
            w.last_rx=w.now;
        }
        if(!equal(f+4,nic.mac,6) || !w.tries) return;
        if(w.phase==AUTH && w.k.sae && f[0]==0xb0 && n>=30) {
            if(le(f+24)==3) sae_receive(f,n);
            return;
        }
        if(w.phase==AUTH && f[0]==0xb0 && n>=30 && !le(f+24) && le(f+26)==2) {
            if(le(f+28)) { fail("AP rejected authentication"); return; }
            w.phase=ASSOC; w.tries=0; w.retry=w.now;
            message="Associating with access point";
        } else if(w.phase==ASSOC && f[0]==0x10 && n>=30) {
            w.aid=le(f+28)&0x3fff;
            if(le(f+26) || !w.aid || w.aid>2007) { fail("AP rejected association"); return; }
            w.last_rx=w.now;
            w.deadline=w.now+10000;
            message="Waiting for beacon timing";
            station(1);
        } else if((f[0]==0xa0 || f[0]==0xc0) && n>=26) {
            disconnect_reason=le(f+24);
            fail("Disconnected by access point");
        }
        return;
    }
    if(w.phase<UPDATE || (f[0]!=8 && f[0]!=0x88) || (f[1]&0x83)!=2) return;
    unsigned hdr=f[0]==8?24:26, secure=!!(f[1]&64);
    if(n<hdr+8+(secure?16:0) || (hdr==26 && (f[24]&128))) return;
    if(secure && !ccmp(&w.k,f,hdr,n,0)) return;
    uint8_t *s=f+hdr+(secure?8:0);
    unsigned bytes=n-hdr-8-(secure?16:0);
    if(!equal(s,snap,6)) return;
    if(be(s+6)==0x888e) {
        if(!w.b.rsn_len || !equal(f+4,nic.mac,6) || !equal(f+16,w.b.ap,6)) return;
        uint8_t response[132]={0x88,0x8e};
        if(bytes<99) return;
        int group=!(be(s+13)&8);
        if(group && (w.phase!=ONLINE || !secure || w.tail-w.head>=16)) return;
        uint64_t previous=w.k.replay;
        int type=handshake(&w.k,nic.mac,w.b.ap,w.b.rsn,w.b.rsn_len,s+8,bytes,response+2);
        if(type==6 && previous!=w.k.replay) renewals++;
        if(type && data(w.b.ap,response,101+be(response+99),type==6,type))
            fail("Wi-Fi key queue full");
        return;
    }
    if(w.phase!=ONLINE || secure!=!!w.b.rsn_len || bytes>1500 || w.rx_tail-w.rx_head>=16) return;
    w.last_rx=w.now;
    Frame *q=&w.rx[w.rx_tail++%16];
    memcpy(q->data,f+4,6); memcpy(q->data+6,f+16,6);
    memcpy(q->data+12,s+6,bytes+2); q->n=bytes+14;
}
static int events(void) {
    for(unsigned i=0;i<32;i++) {
        int ev=iwl_transport__poll(w.now);
        if(ev<0) return fail(iwl_transport__status());
        if(!ev) break;
        unsigned id=iwl_transport__opcode(), n=iwl_transport__length();
        uint8_t *p=iwl_transport__packet();
        last_rx=id;
        if(ev==2) {
            if(reply(p,n)<0) return -1;
        } else if(id<512) {
            switch(id&255) {
            case 0x2a:
                if(time_event(p,n)<0) return -1;
                break;
            case 0xc9:
                /* Do not learn another country from neighboring beacons
                 * while associated. Other sources require revalidation. */
                if(w.phase==ONLINE && n>=4 && p[2]==5) break;
                if(iwl_service__region_notice(p,n)) return fail("Invalid Intel region notice");
                if(w.phase==REGION) break;
                if(w.phase==SELECT) {
                    if(refresh_region()<0) return -1;
                } else if(iwl_service__region_request()) return fail("Region updated / scan again");
                break;
            case 0xc0:
                w.channel=n>=24?le(p+22):0;
                if(w.channel) w.gp=number(p+4,4);
                break;
            case 0xc1:
                if(n>=8 && le(p)<=n-8 && (le(p+4+le(p))&3)==3) receive(p+4,le(p));
                break;
            case 0x1c:
                if(!w.busy || iwl_transport__last_sequence()!=(0x500|w.seq) || n<40 || p[0]!=1)
                    return fail("Unexpected Wi-Fi TX completion");
                tx_status=p[36];
                if(w.phase==ONLINE && tx_status==1) {
                    w.last_ack=w.now;
                    w.probe_at=w.now+8000;
                }
                w.busy=0;
                w.seq=(w.seq+1)&255;
                w.head++;
                if(w.pending && w.head==w.pending) {
                    w.pending=0;
                    if(p[36]==1 || p[36]==2) { w.sent4=1; authorize(); }
                }
                break;
            }
        }
        if(w.phase==FAILED) return -1;
    }
    return 0;
}
int64_t ABI tezz_station_step(int64_t now) {
    w.now=now;
    if(events()<0) return -1;
    if(w.phase!=ONLINE && w.now>=w.deadline) {
        if(w.phase==SELECT) return fail("Scan expired / run wifi scan");
        if(w.phase==SYNC && !w.dtim) return fail("Missing AP beacon timing");
        return fail(w.phase==KEYS?"Key timeout / check password":"Station setup timed out");
    }
    if(w.busy && w.now>=w.tx_timeout) return fail("Intel Wi-Fi TX timed out");
    if(w.phase==PROTECT && w.time_wait && w.now>=w.time_limit)
        return w.time_wait==1?defer_event():protect();
    if(w.phase==DERIVE && (!w.b.rsn_len || w.k.sae || derive(&w.k,w.b.ssid,w.b.ssid_len))) {
        if(w.b.kind==1){
            memcpy(w.reconnect_key,w.k.pmk,32);
            w.reconnect_valid=1;
        }
        uint8_t p[36]={0};
        put32(p+4,2); p[16]=w.b.channel<=14; p[17]=w.b.channel;
        put32(p+20,iwl_scan__tx_chains()); put32(p+24,0x1400|(iwl_scan__rx_chains()<<1));
        message="Setting Wi-Fi channel and queues";
        return command(PHY,8,p,36);
    }
    if(w.phase==ONLINE) {
        // Beacons may be filtered by firmware. Probe an idle AP with a
        // ToDS null frame and use successful delivery as evidence of life.
        if(w.now-w.last_rx>30000 && w.now-w.last_ack>30000){
            w.lost=1;
            return fail("No Wi-Fi traffic or ACK / rescan");
        }
        if(w.now>=w.probe_at && w.tail==w.head) {
            Frame *q=reserve();
            put16(q->data,0x0148);
            memcpy(q->data+16,w.b.ap,6);
            q->n=24;
            w.tail++;
            probes++;
            w.probe_at=w.now+4000;
        }
    }
    if((w.phase==AUTH || w.phase==ASSOC) && w.now>=w.retry && !w.busy) {
        if(w.now>=w.time_limit) {
            w.resume=w.phase;
            return protect();
        }
        if(w.tries>=4 || management()<0) {
            if(w.phase==ASSOC) return fail("No association reply");
            return fail(w.k.sae?"SAE timeout / check password":"No authentication reply");
        }
    }
    if(!w.busy && w.tail!=w.head) {
        Frame *q=&w.tx[w.head%16];
        if(iwl_transport__frame(w.seq,q->data,q->n,w.rate)) return fail("Intel Wi-Fi TX failed");
        w.busy=1;
        w.tx_timeout=w.now+2000;
    }
    return 0;
}
