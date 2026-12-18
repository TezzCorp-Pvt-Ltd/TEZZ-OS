/* Foreground class requests use the same completion dispatcher as storage.
 * The slot remains parked between requests, without an armed HID report. */
#include "ibt.h"
enum { HCI_USB=0x54, UVC_USB=0x55 };
static struct {const char *step; unsigned opcode,status,usb;} av_diag[2];
const char *TEZZ_ABI tezz_av_step(int64_t video){
    const char *s=av_diag[!!video].step;
    return s?s:"idle";
}
int64_t TEZZ_ABI tezz_av_code(int64_t video,int64_t field){
    unsigned i=!!video;
    return field==0?av_diag[i].opcode:field==1?av_diag[i].status:av_diag[i].usb;
}
static int intel_bt(Device *d){return device_ids[d->port]==0x80870a2b;}

static int av_endpoint(Device *d,unsigned type){
    UsbAV *a=&d->av;
    uint32_t *in=d->memory->input;
    memset(in,0,sizeof(d->memory->input));
    in[1]=1u|(1u<<a->ep);
    uint32_t *slot=context(in,1);
    unsigned highest=a->ep;
    if(type==7 && intel_bt(d) && a->rx && a->tx && a->rx!=a->ep){
        in[1]|=(1u<<a->rx)|(1u<<a->tx);
        if(a->rx>highest) highest=a->rx;
        if(a->tx>highest) highest=a->tx;
        reset_ring(&d->notify,d->memory->notify);
        reset_ring(&d->bulk_out,d->memory->bulk_out);
        endpoint_context(context(in,a->rx+1),&d->notify,6,a->rx_size,0);
        endpoint_context(context(in,a->tx+1),&d->bulk_out,2,a->tx_size,0);
    }
    slot[0]=(d->speed<<20)|(highest<<27);
    slot[1]=d->port<<16;
    uint32_t *ep=context(in,a->ep+1);
    reset_ring(&d->interrupt,d->memory->interrupt);
    endpoint_context(ep,&d->interrupt,type,a->packet,type==6?0:interrupt_interval(d->speed,a->period));
    if(type==5){
        ep[1]=(ep[1]&~6u)|(a->burst<<8);
        unsigned payload=a->packet*(1+a->burst);
        ep[4]=payload|(payload<<16);
    }
    return command(CONFIGURE_EP,d->slot,physical(in),0);
}
static int av_bind(Device *d,unsigned length,int bt){
    uint8_t *cfg=d->memory->descriptor;
    if(!av_parse(&d->av,cfg,length,bt)) return 0;
    if(bt && !av_endpoint(d,7)) return 0;
    if(!control(d,0,9,cfg[5],0,0)) return 0;
    d->protocol=bt?HCI_USB:UVC_USB;
    d->parked=1;
    probe_stage[d->port]=bt?16:17;
    return 1;
}
static Device *av_find(unsigned protocol){
    for(unsigned i=0;i<DEVICES;i++){
        Device *d=&devices[i];
        if(d->slot && d->protocol==protocol && d->parked && !d->quarantined &&
           !connection_changed(d->port)) return d;
    }
    return NULL;
}
static int av_fault(Device *d){
    /* A timed-out endpoint can still own the buffer until Disable Slot. */
    av_diag[d->protocol==UVC_USB].usb=last_error[d->port];
    d->parked=0;
    ports_dirty=1;
    probe_stage[d->port]=18;
    return -1;
}
extern const uint8_t tezz_ibt_sfi[],tezz_ibt_sfi_end[],tezz_ibt_ddc[],tezz_ibt_ddc_end[];
typedef struct {
    Device *d;
    uint8_t part[2][257],response[257];
    unsigned used[2],n,secure,booted,dual,downloading;
    int64_t deadline;
    LeSeen *seen;
    int (*classic_event)(void *,const uint8_t *,unsigned);
    void *classic;
} Hci;
enum { WAIT_SECURE=65536, WAIT_BOOT, LISTEN_LE };
/* Intel boot ROM may deliver HCI events on bulk IN. The interrupt pipe
 * stays armed during download. Neither pipe aliases the control buffer. */
static void hci_arm(Hci *h,unsigned j){
    Device *d=h->d;
    if(d->hci_rx[j].trb || d->hci_rx[j].code) return;
    unsigned size=j?d->av.rx_size:d->av.packet;
    d->hci_rx[j].trb=enqueue(j?&d->notify:&d->interrupt,physical(d->memory->av_pages[j]),
                             size,(NORMAL<<TYPE_SHIFT)|IOC|4);
    ring_doorbell(d->slot,j?d->av.rx:d->av.ep);
}
static int hci_decode(Hci *h,const uint8_t *p,unsigned n,unsigned wanted){
    if(h->classic_event){
        if(n==6 && p[0]==15 && word(p+4)==wanted){
            av_diag[0].status=p[2];
            return p[2]?-2:1;
        }
        if(h->classic_event(h->classic,p,n)<0)return -6;
    }
    if(p[0]==62 && h->seen) le_event(h->seen,p,n);
    int result=h->downloading?ibt_result(p,n):0;
    if(result){
        if(result<0){
            av_diag[0].step="Intel firmware rejected";
            av_diag[0].opcode=word(p+4);
            av_diag[0].status=p[6]?p[6]:p[3];
            return -2;
        }
        h->secure=1;
    }
    if(p[0]==255 && n==9 && p[2]==2 && p[3]==0) h->booted=1;
    if(p[0]==15 && n==6 && word(p+4)==wanted && p[2]){
        av_diag[0].status=p[2];
        return -2;
    }
    if(p[0]!=14 || n<6 || word(p+3)!=wanted) return 0;
    memcpy(h->response,p,n);
    h->n=n;
    av_diag[0].status=p[5];
    return p[5]?-2:1;
}
static int hci_wait(Hci *h,unsigned wanted,unsigned ms){
    Device *d=h->d;
    int64_t until=pit__uptime_ms()+ms;
    for(unsigned loop=0;loop<ms*50000u && pit__uptime_ms()<until;loop++){
        if((wanted==WAIT_SECURE && h->secure) || (wanted==WAIT_BOOT && h->booted)) return 0;
        Trb e;
        if(event(&e)) dispatch_event(&e);
        for(unsigned j=0;j<=h->dual;j++){
            unsigned cc=d->hci_rx[j].code;
            if(!cc){ hci_arm(h,j); continue; }
            if(cc!=SUCCESS && cc!=SHORT_PACKET){
                last_error[d->port]=cc;
                return -1;
            }
            int done=0;
            for(unsigned k=0;k<d->hci_rx[j].bytes;k++){
                uint8_t *p=h->part[j];
                p[h->used[j]++]=d->memory->av_pages[j][k];
                if(h->used[j]>=2 && h->used[j]==p[1]+2u){
                    int r=hci_decode(h,p,h->used[j],wanted);
                    h->used[j]=0;
                    if(r) done=r;
                    if(r<0){d->hci_rx[j].code=0;return r;}
                }
            }
            d->hci_rx[j].code=0;
            hci_arm(h,j);
            if(done) return 0;
        }
        __asm__ volatile("pause");
    }
    return wanted==LISTEN_LE?0:-1;
}
static int hci_cmd(Hci *h,unsigned opcode,const uint8_t *args,unsigned n){
    Device *d=h->d;
    uint8_t *b=d->memory->descriptor;
    av_diag[0].opcode=opcode;
    av_diag[0].status=0;
    h->n=0;
    for(unsigned j=0;j<=h->dual;j++) hci_arm(h,j);
    b[0]=opcode; b[1]=opcode>>8; b[2]=n;
    if(n) memcpy(b+3,args,n);
    if(opcode==0xfc09){
        unsigned sent=0;
        if(!bulk_transfer_ms(d,d->av.tx,&d->bulk_out,physical(b),n+3,&sent,800) || sent!=n+3) return -1;
    }else if(!control(d,0x20,0,0,0,n+3)) return -1;
    return opcode==0xfc01?hci_wait(h,WAIT_BOOT,1500):hci_wait(h,opcode,900);
}
static int ibt_send(void *ctx,unsigned type,const uint8_t *data,unsigned n){
    Hci *h=ctx;
    if(pit__uptime_ms()>=h->deadline) return -1;
    uint8_t block[253];
    block[0]=type;
    memcpy(block+1,data,n);
    return hci_cmd(h,0xfc09,block,n+1);
}
static int ibt_start(Hci *h){
    UsbAV *a=&h->d->av;
    h->dual=a->rx && a->tx && a->rx!=a->ep;
    av_diag[0].step="Intel version";
    int rc=hci_cmd(h,0xfc05,NULL,0);
    if(rc) return rc;
    if(h->n!=15 || h->response[6]!=0x37) return -5;
    if(h->response[9]==0x23){h->dual=0;return 0;}
    if(h->response[7]!=12 || h->response[9]!=6 || !a->rx || !a->tx || a->rx==a->ep) return -5;
    av_diag[0].step="Intel boot parameters";
    rc=hci_cmd(h,0xfc0d,NULL,0);
    if(rc) return rc;
    if(h->n!=28 || word(h->response+9)!=16 || h->response[26]) return -5;
    uint32_t boot=0;
    unsigned size=(uintptr_t)tezz_ibt_sfi_end-(uintptr_t)tezz_ibt_sfi;
    av_diag[0].step="Intel ibt-12-16";
    if(ibt_image(tezz_ibt_sfi,size,&boot,NULL,NULL)) return -5;
    h->downloading=1;
    h->deadline=pit__uptime_ms()+15000;
    if(ibt_image(tezz_ibt_sfi,size,&boot,ibt_send,h)) return -1;
    av_diag[0].step="Intel signature";
    rc=hci_wait(h,WAIT_SECURE,5000);
    h->downloading=0;
    if(rc==-1 && !last_error[h->d->port]) av_diag[0].step="Intel result timed out";
    if(rc) return rc;
    av_diag[0].step="Intel boot";
    uint8_t start[8]={0,1,0,1};
    memcpy(start+4,&boot,4);
    rc=hci_cmd(h,0xfc01,start,8);
    if(rc) return rc;
    h->dual=0;
    rc=hci_cmd(h,0xfc05,NULL,0);
    if(rc) return rc;
    if(h->n!=15 || h->response[9]!=0x23) return -5;
    av_diag[0].step="Intel DDC";
    size=(uintptr_t)tezz_ibt_ddc_end-(uintptr_t)tezz_ibt_ddc;
    for(unsigned i=0;i<size;){
        unsigned n=tezz_ibt_ddc[i]+1u;
        if(n<3 || n>size-i || n>255) return -5;
        rc=hci_cmd(h,0xfc8b,tezz_ibt_ddc+i,n);
        if(rc) return rc;
        i+=n;
    }
    return 0;
}
static int hci_run(Hci *h,int scan){
    Device *d=h->d;
    int rc;
    if(!d->av.ready){
        if(intel_bt(d) && (rc=ibt_start(h))) return rc;
        av_diag[0].step="HCI reset";
        if((rc=hci_cmd(h,0xc03,NULL,0))) return rc;
    }
    av_diag[0].step="HCI version";
    if((rc=hci_cmd(h,0x1001,NULL,0))) return rc;
    if(h->n!=14) return -1;
    d->av.ready=1;
    if(!scan) return h->response[6];
    const uint8_t mask[]={0xff,0xff,0xfb,0xff,0x07,0xf8,0xbf,0x3d};
    const uint8_t le_mask[]={2,0,0,0,0,0,0,0};
    const uint8_t params[]={0,0x30,0,0x30,0,0,0},on[]={1,1},off[]={0,0};
    av_diag[0].step="LE scan setup";
    if((rc=hci_cmd(h,0xc01,mask,8)) || (rc=hci_cmd(h,0x2001,le_mask,8)) ||
       (rc=hci_cmd(h,0x200b,params,7))) return rc;
    LeSeen seen={0};
    h->seen=&seen;
    rc=hci_cmd(h,0x200c,on,2);
    if(rc==-2) return rc;
    av_diag[0].step="LE listen";
    if(!rc) rc=hci_wait(h,LISTEN_LE,1200);
    if(!rc) av_diag[0].step="LE stop";
    int stop=hci_cmd(h,0x200c,off,2);
    if(rc || stop) return -1;
    return seen.count;
}
int64_t TEZZ_ABI tezz_bt(int64_t scan){
    if(hub_pending || hid_only) return -3;
    Device *d=av_find(HCI_USB);
    if(!d) return -4;
    memset(&av_diag[0],0,sizeof(av_diag[0]));
    last_error[d->port]=0;
    Hci h={.d=d};
    int rc=hci_run(&h,!!scan);
    if(rc>=0) av_diag[0].step=scan?"scan complete":"ready";
    return rc==-1?av_fault(d):rc;
}

#include "bt_classic.h"

static int probe_video(Device *d){
    UsbAV *a=&d->av;
    unsigned n=a->version>=0x0150?48:a->version>=0x0110?34:26;
    uint8_t *p=d->memory->descriptor;
    memset(p,0,n);
    p[0]=1; p[2]=a->format; p[3]=a->frame;
    memcpy(p+4,&a->interval,4);
    av_diag[1].step="UVC set probe";
    if(!control(d,0x21,1,0x100,a->video,n)) return 0;
    av_diag[1].step="UVC get probe";
    if(!control(d,0xa1,0x81,0x100,a->video,n)) return 0;
    uint32_t max;
    memcpy(&max,p+22,4);
    av_diag[1].status=max;
    av_diag[1].step="UVC payload";
    if(p[2]!=a->format || p[3]!=a->frame || !max || !av_choose(a,max)) return -1;
    av_diag[1].opcode=a->alt;
    av_diag[1].step="UVC commit";
    return control(d,0x21,1,0x200,a->video,n);
}
static uint64_t video_queue(Device *d,unsigned j,unsigned size){
    /* TLBPC is the zero-based packet count in the final HS burst. */
    unsigned flags=(5u<<TYPE_SHIFT)|(1u<<31)|(d->av.burst<<16)|IOC|4;
    return enqueue(&d->interrupt,physical(d->memory->av_pages[j]),size,flags);
}
static int capture(Device *d,uint8_t *dest,unsigned limit){
    UsbAV *a=&d->av;
    VideoFrame state={0};
    int64_t deadline=pit__uptime_ms()+2000;
    unsigned size=a->bulk?av_diag[1].status:a->packet*(1+a->burst);
    uint64_t queue[12];
    if(!a->bulk){
        for(unsigned i=0;i<12;i++) queue[i]=video_queue(d,i,size);
        ring_doorbell(d->slot,a->ep);
    }
    av_diag[1].step=a->bulk?"UVC bulk":"UVC isochronous";
    for(unsigned i=0;i<16000 && pit__uptime_ms()<deadline;i++){
        unsigned actual=0,j=a->bulk?0:i%12;
        uint8_t *p=d->memory->av_pages[j];
        if(a->bulk){
            if(!bulk_transfer_ms(d,a->ep,&d->interrupt,physical(p),size,&actual,300)) return -1;
        }else{
            Trb result={0};
            unsigned code=completion_ms(TRANSFER_EVENT,queue[j],&result,300);
            unsigned residual=result.status&0xffffff;
            if(code==23 || code==3){
                state.started=0;
            }else if((code!=SUCCESS && code!=SHORT_PACKET) || residual>size){
                last_error[d->port]=code?code:255;
                return -1;
            }else actual=size-residual;
        }
        int bytes=av_packet(&state,dest,limit,p,actual);
        if(bytes) return bytes;
        if(!a->bulk){
            queue[j]=video_queue(d,j,size);
            ring_doorbell(d->slot,a->ep);
        }
    }
    return 0;
}
int64_t TEZZ_ABI tezz_camera(int64_t action,uint8_t *dest,int64_t limit){
    Device *d=av_find(UVC_USB);
    if(!d) return -4;
    UsbAV *a=&d->av;
    if(action==0) return a->version;
    if(action==1) return a->ep?(a->width<<16)|a->height:0;
    if(hub_pending || hid_only) return -3;
    memset(&av_diag[1],0,sizeof(av_diag[1]));
    av_diag[1].step="UVC mode";
    last_error[d->port]=0;
    if(action!=2 || !a->ep || !dest || limit<=0 || limit>1048576 || d->speed!=3) return -2;
    int probe=probe_video(d);
    if(probe<0) return -2;
    if(!probe) return av_fault(d);
    av_diag[1].step="UVC endpoint";
    if(!av_endpoint(d,a->bulk?6:5)) return av_fault(d);
    av_diag[1].step="UVC start";
    if(a->alt && !control(d,1,11,a->alt,a->video,0)) return av_fault(d);
    int result=capture(d,dest,(unsigned)limit);
    /* Retire outstanding DMA before reusing the ring or returning a frame. */
    if(result>=0) av_diag[1].step="UVC stop";
    int stopped=1;
    if(!a->bulk){
        unsigned cc=submit_command((STOP_EP<<TYPE_SHIFT)|(a->ep<<16)|(d->slot<<24),0,0);
        if(cc!=SUCCESS){last_error[d->port]=cc?cc:255;stopped=0;}
        if(!control(d,1,11,0,a->video,0)) stopped=0;
    }
    if(submit_command((CONFIGURE_EP<<TYPE_SHIFT)|(1u<<9)|(d->slot<<24),0,0)!=SUCCESS || !stopped || result<0)
        return av_fault(d);
    av_diag[1].step=result?"photo captured":"no complete JPEG";
    return result;
}
