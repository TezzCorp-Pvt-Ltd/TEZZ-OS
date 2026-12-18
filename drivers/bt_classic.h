#include "wav.h"

/* Intel USB HCI, one locally selected BR/EDR peer. No stored keys, PIN
 * fallback, automatic incoming links or background pairing. */
typedef struct {
    uint8_t addr[6],mode;
    char text[18];
} ClassicPeer;
static ClassicPeer nearby[8];
static unsigned nearby_count;
static int64_t nearby_until;

typedef struct {
    Hci *h;
    ClassicPeer *peer;
    unsigned handle,connected,ssp,auth,encrypted,done,reply,fail,credits,limit,acl_size;
    uint8_t packet[1040],sdu[1024],answer[672];
    unsigned used,have,answer_len,signal,media,id,tag,local,remote,accepted,configured,peer_ok;
} Classic;

static void remember_peer(const uint8_t *addr,unsigned mode){
    static const char digits[]="0123456789ABCDEF";
    for(unsigned i=0;i<nearby_count;i++)if(!memcmp(addr,nearby[i].addr,6))return;
    if(nearby_count>=8)return;
    ClassicPeer *p=nearby+nearby_count++;
    memcpy(p->addr,addr,6);
    p->mode=mode<=2?mode:1;
    for(int i=0;i<6;i++){
        unsigned b=addr[5-i];
        p->text[3*i]=digits[b>>4];
        p->text[3*i+1]=digits[b&15];
        p->text[3*i+2]=i==5?0:':';
    }
}
const char *TEZZ_ABI tezz_bt_peer(int64_t i){
    return i>=0 && i<nearby_count?nearby[i].text:"";
}
static int classic_event(void *ctx,const uint8_t *p,unsigned n){
    Classic *c=ctx;
    if(n<2 || p[1]+2u!=n)return -1;
    if(!c->peer){
        if(p[0]==1 && n==3){c->done=1;c->fail=p[2];}
        if(p[0]==2 && n>=3 && n==3u+14u*p[2])
            for(unsigned i=0;i<p[2];i++)remember_peer(p+3+6*i,p[3+6*p[2]+i]);
        return 0;
    }
    if(p[0]==3 && n==13 && !memcmp(p+5,c->peer->addr,6)){
        if(p[2] || p[11]!=1)return -1;
        c->connected=1;c->handle=word(p+3);
    }
    if(c->connected && n>=5 && word(p+3)==c->handle){
        if(p[0]==5){c->connected=0;return -1;}
        if(p[0]==6){if(p[2])return -1;c->auth=1;}
        if(p[0]==8 && n==6){if(p[2]||!p[5])return -1;c->encrypted=1;}
    }
    if(p[0]==0x36 && n==9 && !memcmp(p+3,c->peer->addr,6)){
        if(!c->connected || p[2])return -1;
        c->ssp=1;
    }
    if(p[0]==19 && n>=3 && n==3u+4u*p[2]){
        for(unsigned i=0;i<p[2];i++)if(word(p+3+4*i)==c->handle){
            c->credits+=word(p+5+4*i);
            if(c->credits>c->limit)c->credits=c->limit;
        }
    }
    if(n>=8 && !memcmp(p+2,c->peer->addr,6)){
        unsigned op=0;
        if(p[0]==0x17 && n==8)op=0x040c; /* Link Key Negative */
        if(p[0]==0x31 && n==8)op=0x042b; /* NoInputNoOutput */
        if(p[0]==0x33 && n==12)op=0x042c; /* Just Works */
        if(p[0]==0x16 || p[0]==0x34)return -1;
        if(op){
            if(!c->connected || c->reply || c->auth)return -1;
            c->reply=op;
        }
    }
    return 0;
}
static int classic_wait(Classic *c,unsigned *flag,unsigned timeout){
    Hci *h=c->h;
    int64_t end=pit__uptime_ms()+timeout;
    while(!*flag && pit__uptime_ms()<end){
        int rc;
        if(c->reply){
            unsigned opcode=c->reply;
            uint8_t args[9]={0,0,0,0,0,0,3,0,0};
            memcpy(args,c->peer->addr,6);
            c->reply=0;
            rc=hci_cmd(h,opcode,args,opcode==0x042b?9:6);
        }else rc=hci_wait(h,LISTEN_LE,2);
        if(rc)return rc;
    }
    return *flag && !c->fail?0:-6;
}
static int classic_link(Classic *c){
    Hci *h=c->h;
    int rc;
    /* Default classic mask with SSP events. */
    uint8_t mask[]={255,255,251,255,7,248,191,61},one=1;
    av_diag[0].step="SSP setup";
    if((rc=hci_cmd(h,0x0c01,mask,8)) || (rc=hci_cmd(h,0x0c56,&one,1)))return rc;
    if(!c->peer){
        uint8_t inquiry[]={0x33,0x8b,0x9e,4,8},standard=0;
        av_diag[0].step="Classic discovery";
        if((rc=hci_cmd(h,0x0c45,&standard,1)) || (rc=hci_cmd(h,0x0401,inquiry,5)))return rc;
        if((rc=classic_wait(c,&c->done,6500)))return rc;
        nearby_until=pit__uptime_ms()+60000;
        return nearby_count;
    }
    if((rc=hci_cmd(h,0x1005,NULL,0)))return rc;
    if(h->n!=13)return -6;
    c->acl_size=word(h->response+6);
    c->limit=c->credits=word(h->response+9);
    if(!c->limit || c->acl_size<64)return -6;
    uint8_t create[13]={0,0,0,0,0,0,0x18,0xcc,1,0,0,0,1};
    memcpy(create,c->peer->addr,6);
    create[8]=c->peer->mode;
    av_diag[0].step="Classic connect";
    if((rc=hci_cmd(h,0x0405,create,13)) || (rc=classic_wait(c,&c->connected,8000)))return rc;
    uint8_t link[]={c->handle,c->handle>>8,1};
    av_diag[0].step="Just Works authentication";
    if((rc=hci_cmd(h,0x0411,link,2)) || (rc=classic_wait(c,&c->auth,15000)))return rc;
    if(!c->ssp)return -6;
    av_diag[0].step="Link encryption";
    if(!c->encrypted && ((rc=hci_cmd(h,0x0413,link,3)) ||
                         (rc=classic_wait(c,&c->encrypted,5000))))return rc;
    if((rc=hci_cmd(h,0x1408,link,2)))return rc;
    return h->n==9 && word(h->response+6)==c->handle && h->response[8]==16?0:-6;
}

#include "bt_audio.h"

int64_t TEZZ_ABI tezz_bt_classic(int64_t op,int64_t index,const void *pcm,int64_t bytes){
    Wave audio;
    if(op==3 && (bytes<44||bytes>4194304||!wav_parse(&audio,pcm,bytes)||
                 audio.frames>10*audio.rate))return -8;
    if(hub_pending||hid_only)return -3;
    Device *d=av_find(HCI_USB);
    if(!d||!intel_bt(d)||!d->av.rx||!d->av.tx)return -4;
    if(op && (index<1 || index>nearby_count || pit__uptime_ms()>=nearby_until))return -7;
    if(!op){nearby_count=0;nearby_until=0;}
    memset(&av_diag[0],0,sizeof av_diag[0]);
    last_error[d->port]=0;
    Hci h={.d=d};
    Classic c={.h=&h,.peer=op?nearby+index-1:NULL};
    int rc=hci_run(&h,0);
    if(rc>=0){
        h.classic=&c; h.classic_event=classic_event;
        rc=classic_link(&c);
        if(!rc && op>=2)rc=bt_stream(&c,op==3?&audio:NULL);
        /* End this temporary session even after protocol rejection. */
        h.classic_event=NULL;
        if(rc!=-1 && op){
            unsigned status=av_diag[0].status,cmd=av_diag[0].opcode;
            if(hci_cmd(&h,0x0c03,NULL,0))rc=-1;
            else{av_diag[0].status=status;av_diag[0].opcode=cmd;}
        }
    }
    if(rc>=0)av_diag[0].step=op>=2?"Audio sent":op?"Encrypted session tested":"Discovery complete";
    return rc==-1?av_fault(d):rc;
}
