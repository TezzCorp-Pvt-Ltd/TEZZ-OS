/* Exercise HCI/ACL framing on a host without USB or a radio. */
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#define TEZZ_ABI
enum {SUCCESS=1,SHORT_PACKET=13,LISTEN_LE,HCI_USB};
typedef struct {
    uint8_t av_pages[3][4096];
} Mem;
typedef struct {
    int port,bulk_out;
    Mem *memory;
    struct {int rx,tx;} av;
    struct {int code,bytes;} hci_rx[2];
} Device;
typedef struct {
    Device *d;
    uint8_t response[257];
    int n;
    void *classic;
    int (*classic_event)(void *,const uint8_t *,unsigned);
} Hci;
static int hub_pending,hid_only,last_error[1];
static struct {unsigned opcode,status;const char *step;} av_diag[1];
static int64_t pit__uptime_ms(void){static int64_t now;return (now++)/8;}
static Mem buffers;
static Device headset={.memory=&buffers,.av={1,2}};
static unsigned simulate,frames,stage,acked,resets,short_key;
static int hci_wait(Hci *h,int op,int t){
    if(!simulate)return -1;
    if(acked){
        uint8_t evt[]={19,5,1,23,0,acked,0};
        acked=0;
        return h->classic_event(h->classic,evt,sizeof evt);
    }
    return 0;
}
static int hci_cmd(Hci *h,int op,const uint8_t *p,int n){
    #define EVENT(...) do{uint8_t e[]={__VA_ARGS__};assert(!h->classic_event(h->classic,e,sizeof e));}while(0)
    memset(h->response,0,sizeof h->response);
    if(op==0x1005){h->n=13;h->response[7]=4;h->response[9]=2;}
    else if(op==0x0405){assert(n==13&&p[0]==1);EVENT(3,11,0,23,0,1,2,3,4,5,6,1,0);}
    else if(op==0x0411){EVENT(0x17,6,1,2,3,4,5,6);}
    else if(op==0x040c){EVENT(0x31,6,1,2,3,4,5,6);}
    else if(op==0x042b){assert(n==9&&p[6]==3);EVENT(0x33,10,1,2,3,4,5,6,0,0,0,0);}
    else if(op==0x042c){EVENT(0x36,7,0,1,2,3,4,5,6);EVENT(6,3,0,23,0);}
    else if(op==0x0413){EVENT(8,4,0,23,0,1);}
    else if(op==0x1408){h->n=9;h->response[6]=23;h->response[8]=short_key?7:16;}
    else if(op==0x0c03)resets++;
    else assert(op==0x0c01||op==0x0c56);
    return 0;
    #undef EVENT
}
static int hci_run(Hci *h,int mode){return simulate?8:-1;}
static void hci_arm(Hci *h,int j){}
static int intel_bt(Device *d){return 1;}
static Device *av_find(int id){return &headset;}
static int av_fault(Device *d){return -1;}
static unsigned word(const uint8_t *p){return p[0]+256*p[1];}
static uintptr_t physical(void *p){return (uintptr_t)p;}
static int bulk_transfer_ms(Device *d,int ep,int *ring,uintptr_t ptr,unsigned len,unsigned *n,int ms){
    *n=len;
    if(!simulate)return 1;
    ++acked;
    const uint8_t *buf=(void *)ptr,*p=buf+8;
    assert(ep==2&&word(buf)==0x2017&&word(buf+2)==len-4&&word(buf+4)==len-8);
    unsigned cid=word(buf+6);
    uint8_t answer[64]={23,32,0,0,0,0,1,0};
    unsigned size=0;
    if(cid==1){
        if(p[0]==2){
            assert(word(p+4)==25);
            uint8_t accept[]={3,p[1],8,0,p[6]+8,0,p[6],0,0,0,0,0};
            size=sizeof accept;memcpy(answer+8,accept,size);
        }else if(p[0]==4){
            uint8_t cfg[]={5,p[1],6,0,p[4]-8,0,0,0,0,0,4,9,4,0,p[4]-8,0,0,0};
            size=sizeof cfg;memcpy(answer+8,cfg,size);
        }else{assert(p[0]==5);return 1;}
    }else if(cid==72){
        static const unsigned commands[]={1,2,3,6,7,9,8};
        assert(stage<7 && p[1]==commands[stage++]);
        answer[6]=64;answer[8]=p[0]|2;answer[9]=p[1];size=2;
        if(p[1]==1){answer[10]=8;answer[11]=8;size=4;}
        if(p[1]==2){
            uint8_t caps[]={1,0,7,6,0,0,255,255,2,53};
            memcpy(answer+10,caps,sizeof caps);size+=sizeof caps;
        }
        if(p[1]==3)assert(len==22&&p[2]==8&&p[3]==4);
    }else{
        assert(cid==73&&stage==5&&len==93&&p[12]==1&&p[13]==0x9c);
        assert((unsigned)(p[2]*256+p[3])==frames);
        assert((unsigned)(p[5]*65536+p[6]*256+p[7])==128*frames);
        frames++;return 1;
    }
    answer[2]=size+4;answer[4]=size;
    assert(!d->hci_rx[1].code);
    memcpy(d->memory->av_pages[1],answer,size+8);
    d->hci_rx[1].code=SHORT_PACKET;d->hci_rx[1].bytes=size+8;
    return 1;
}
#include "../drivers/bt_classic.h"

int main(int argc,char **argv){
    Classic c={0};
    uint8_t inquiry[17]={2,15,1,1,2,3,4,5,6,1};
    assert(!classic_event(&c,inquiry,17));
    assert(!classic_event(&c,inquiry,17));
    assert(nearby_count==1 && !strcmp(tezz_bt_peer(0),"06:05:04:03:02:01"));
    c.peer=nearby;
    uint8_t link[]={3,11,0,23,0,1,2,3,4,5,6,1,0};
    assert(!classic_event(&c,link,13)&&c.connected&&c.handle==23);
    uint8_t ask[]={0x33,10,1,2,3,4,5,7,0,0,0,0};
    assert(!classic_event(&c,ask,12)&&!c.reply);
    ask[7]=6;
    assert(!classic_event(&c,ask,12)&&c.reply==0x42c);
    c.reply=0;
    uint8_t paired[]={0x36,7,5,1,2,3,4,5,6};
    assert(classic_event(&c,paired,9)<0&&!c.ssp);
    paired[2]=0;
    assert(!classic_event(&c,paired,9)&&c.ssp);
    uint8_t auth[]={6,3,0,23,0},enc[]={8,4,0,23,0,1};
    assert(!classic_event(&c,auth,5)&&c.auth&&!c.encrypted);
    assert(!classic_event(&c,enc,6)&&c.encrypted);
    assert(classic_event(&c,ask,12)<0);
    c.tag=2;
    uint8_t a[]={23,32,5,0,4,0,64,0,34},b[]={23,16,3,0,1,8,8};
    assert(!bt_acl(&c,a,sizeof a)&&!c.answer_len);
    assert(!bt_acl(&c,b,sizeof b)&&c.answer_len==4&&c.answer[1]==1);
    assert(bt_acl(&c,b,sizeof b)<0);
    assert(bt_acl(&c,a,1)<0);
    Mem memory={0};
    Device dev={.memory=&memory};
    Hci h={.d=&dev};
    c.h=&h;c.local=64;c.id=1;c.credits=2;c.acl_size=1024;
    uint8_t accept[]={3,1,8,0,72,0,64,0,0,0,0,0};
    assert(!bt_signal(&c,accept,sizeof accept)&&c.accepted&&c.remote==72);
    c.id++;
    uint8_t cfg[]={4,7,8,0,64,0,0,0,1,2,64,0};
    assert(bt_signal(&c,cfg,sizeof cfg)<0 && !c.peer_ok);
    cfg[10]=128;
    assert(!bt_signal(&c,cfg,sizeof cfg)&&c.peer_ok&&c.credits==1);
    assert(memory.av_pages[2][8]==5 && memory.av_pages[2][12]==72);
    uint8_t ok[]={5,2,6,0,64,0,0,0,0,0};
    assert(!bt_signal(&c,ok,sizeof ok)&&c.configured);
    uint8_t caps[]={1,0,7,6,0,0,255,255,2,53};
    assert(sbc_supported(caps,sizeof caps)&&!sbc_supported(caps,sizeof caps-1));
    caps[6]=1;
    assert(!sbc_supported(caps,sizeof caps));
    uint8_t frame[72];
    sbc_test_frame(frame,0);
    if(argc==2){
        FILE *out=fopen(argv[1],"wb");assert(out);
        for(int i=0;i<375;i++)assert(fwrite(frame,1,72,out)==72);
        fclose(out);
    }else if(argc==3){
        FILE *in=fopen(argv[1],"rb");assert(in);
        static uint8_t pcm[256000];
        Wave w;
        assert(wav_parse(&w,pcm,fread(pcm,1,sizeof pcm,in)));
        fclose(in);
        FILE *out=fopen(argv[2],"wb");assert(out);
        SbcFilter filter={0};
        while(w.index<w.frames){
            sbc_pcm(&filter,&w,frame);
            assert(fwrite(frame,1,72,out)==72);
        }
        fclose(out);
    }
    simulate=1;nearby_until=60000;
    short_key=1;
    assert(tezz_bt_classic(2,1,NULL,0)==-6&&resets==1&&!frames);
    short_key=0;
    int rc=tezz_bt_classic(2,1,NULL,0);
    if(rc)fprintf(stderr,"step %s rc %d stage %u frames %u\n",av_diag[0].step,rc,stage,frames);
    assert(!rc);
    assert(resets==2&&frames==375&&stage==7);
    puts("PASS simulated SSP, short key rejection, L2CAP, AVDTP and 375 SBC packets");
}
