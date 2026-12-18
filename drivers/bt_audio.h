/* One outgoing AVDTP source stream. Basic-mode L2CAP with default 672
 * byte receive MTU. No persistent channels or other profiles. */
static void bt16(uint8_t *p,unsigned x){p[0]=x;p[1]=x>>8;}
static int bt_send(Classic *c,unsigned cid,const uint8_t *data,unsigned n){
    if(!c->encrypted || !c->connected || n>672 || n+4>c->acl_size)return -6;
    Device *d=c->h->d;
    if(!c->credits){
        int rc=classic_wait(c,&c->credits,1200);
        if(rc)return rc;
    }
    uint8_t *buf=d->memory->av_pages[2];
    bt16(buf,c->handle|0x2000);
    bt16(buf+2,n+4);
    bt16(buf+4,n);
    bt16(buf+6,cid);
    memcpy(buf+8,data,n);
    unsigned sent=0;
    c->credits--;
    return bulk_transfer_ms(d,d->av.tx,&d->bulk_out,physical(buf),n+8,&sent,800)&&sent==n+8?0:-1;
}
static int bt_signal(Classic *c,const uint8_t *p,unsigned n){
    while(n>=4){
        unsigned code=p[0],id=p[1],len=word(p+2);
        p+=4;n-=4;
        if(!id||len>n)return -6;
        uint8_t reply[16]={0,id};
        if(code==3 && len==8 && id==c->id && word(p+2)==c->local){
            if(word(p+4)==0){
                if(word(p)<64)return -6;
                c->remote=word(p);
                c->accepted=1;
            }else if(word(p+4)!=1)return -6;
        }else if(code==4 && len>=4 && word(p)==c->local){
            if(!c->remote||word(p+2))return -6;
            for(unsigned i=4;i<len;){
                if(i+2>len||i+2+p[i+1]>len)return -6;
                if((p[i]&127)==1){
                    if(p[i+1]!=2||word(p+i+2)<128)return -6;
                }else if(!(p[i]&128))return -6;
                i+=2+p[i+1];
            }
            reply[0]=5;reply[2]=6;
            bt16(reply+4,c->remote);
            c->peer_ok=1;
        }else if(code==5 && len>=6 && id==c->id && word(p)==c->local){
            if(word(p+2)||word(p+4))return -6;
            c->configured=1;
        }else if(code==10 && len==2){
            reply[0]=11;reply[2]=4;
            bt16(reply+4,word(p));
            if(word(p)==2)reply[2]=8;
            else reply[6]=1;
        }else if(code==2 && len==4){
            reply[0]=3;reply[2]=8;
            bt16(reply+6,word(p+2));reply[8]=2;
        }else if(code==6||code==1)return -6;
        if(reply[0]){
            int rc=bt_send(c,1,reply,reply[2]+4);
            if(rc)return rc;
        }
        p+=len;n-=len;
    }
    return n?-6:0;
}
static int bt_acl(Classic *c,const uint8_t *p,unsigned n){
    if(n<4 || word(p+2)!=n-4 || !c->encrypted || !c->connected)return -6;
    unsigned head=word(p),pb=(head>>12)&3;
    if((head&4095)!=c->handle)return 0;
    if(pb==2)c->have=0;
    else if(pb!=1||!c->have)return -6;
    if(n-4>sizeof c->sdu-c->have)return -6;
    memcpy(c->sdu+c->have,p+4,n-4);
    c->have+=n-4;
    if(c->have<4)return 0;
    unsigned len=word(c->sdu),cid=word(c->sdu+2);
    if(len>672||c->have>len+4)return -6;
    if(c->have<len+4)return 0;
    c->have=0;
    const uint8_t *data=c->sdu+4;
    if(cid==1)return bt_signal(c,data,len);
    if(cid==64 && len>=2 && (data[0]>>4)==c->tag && (data[0]&3)){
        if((data[0]&15)!=2)return -6;
        memcpy(c->answer,data,len);
        c->answer_len=len;
    }
    return 0;
}
static int bt_pump(Classic *c){
    Device *d=c->h->d;
    hci_arm(c->h,1);
    int rc=hci_wait(c->h,LISTEN_LE,1);
    if(rc)return rc;
    unsigned cc=d->hci_rx[1].code;
    if(!cc)return 0;
    if(cc!=SUCCESS && cc!=SHORT_PACKET)return -1;
    unsigned bytes=d->hci_rx[1].bytes;
    d->hci_rx[1].code=0;
    for(unsigned i=0;i<bytes;i++){
        c->packet[c->used++]=d->memory->av_pages[1][i];
        if(c->used<4)continue;
        unsigned size=4+word(c->packet+2);
        if(size>sizeof c->packet)return -6;
        if(c->used==size){
            c->used=0;
            rc=bt_acl(c,c->packet,size);
            if(rc)return rc;
        }
    }
    hci_arm(c->h,1);
    return 0;
}
static int bt_until(Classic *c,unsigned *flag){
    int64_t end=pit__uptime_ms()+3000;
    while(!*flag){
        if(pit__uptime_ms()>=end)return -6;
        int rc=bt_pump(c);
        if(rc)return rc;
    }
    return 0;
}
static int bt_channel(Classic *c,unsigned local,unsigned *remote){
    c->local=local;
    c->remote=c->accepted=c->configured=c->peer_ok=0;
    uint8_t req[]={2,++c->id,4,0,25,0,local,0};
    int rc=bt_send(c,1,req,sizeof req);
    if(rc || (rc=bt_until(c,&c->accepted)))return rc;
    uint8_t cfg[]={4,++c->id,4,0,c->remote,c->remote>>8,0,0};
    if((rc=bt_send(c,1,cfg,sizeof cfg)) || (rc=bt_until(c,&c->configured)) ||
       (rc=bt_until(c,&c->peer_ok)))return rc;
    *remote=c->remote;
    return 0;
}
static int avdtp(Classic *c,unsigned cmd,const uint8_t *payload,unsigned n){
    uint8_t buf[32];
    if(n>sizeof buf-2)return -6;
    c->tag=(c->tag+1)&15;
    c->answer_len=0;
    buf[0]=c->tag<<4;buf[1]=cmd;
    if(n)memcpy(buf+2,payload,n);
    int rc=bt_send(c,c->signal,buf,n+2);
    if(rc || (rc=bt_until(c,&c->answer_len)))return rc;
    return c->answer[1]==cmd?0:-6;
}
static void sbc_crc(uint8_t *p){
    uint8_t crc=15;
    for(int i=1;i<8;i++)if(i!=3){
        for(int bit=7;bit>=0;bit--){
            unsigned diff=(crc>>7)^((p[i]>>bit)&1);
            crc=(crc<<1)^(diff?0x1d:0);
        }
    }
    p[3]=crc;
}
/* 48kHz mono, 16 blocks, SNR, eight equal scale factors, bitpool 32.
 * Four bits per subband. Only the low subband carries the test signal. */
static void sbc_test_frame(uint8_t *p,unsigned phase){
    static const uint8_t wave[16]={8,10,12,13,14,13,12,10,7,5,3,2,1,2,3,5};
    p[0]=0x9c;p[1]=0xf3;p[2]=32;
    memset(p+4,0xaa,4);
    sbc_crc(p);
    memset(p+8,0x77,64);
    for(int i=0;i<16;i++)p[8+i*4]=(wave[(i+phase)&15]<<4)|7;
}
/* FIR analysis bank. The 80-tap prototype is a Hann-windowed sinc
 * with cutoff 1/16 cycles/sample. Fold alternating 16-tap groups into
 * the cosine modulation. Q15 coefficients, Q14 cosine table. */
typedef struct { int16_t samples[80]; } SbcFilter;
static void sbc_pcm(SbcFilter *filter,Wave *w,uint8_t *p){
    static const int16_t prototype[80]={
        0,0,1,4,7,10,12,9,
        0,-15,-36,-58,-77,-85,-77,-49,
        0,-67,-141,-211,-261,-273,-237,-145,
        0,184,383,564,690,722,630,390,
        0,528,1162,1854,2544,3168,3665,3985,
        4096,3985,3665,3168,2544,1854,1162,528,
        0,390,630,722,690,564,383,184,
        0,-145,-237,-273,-261,-211,-141,-67,
        0,-49,-77,-85,-77,-58,-36,-15,
        0,9,12,10,7,4,1,0,
    };
    static const int16_t cosines[32]={
        16384,16069,15137,13623,11585,9102,6270,3196,
        0,-3196,-6270,-9102,-11585,-13623,-15137,-16069,
        -16384,-16069,-15137,-13623,-11585,-9102,-6270,-3196,
        0,3196,6270,9102,11585,13623,15137,16069,
    };
    uint32_t frame[128];
    int bands[128],peak=0;
    wav_render(w,frame,128,25);
    int16_t *x=filter->samples;
    for(unsigned block=0;block<16;block++){
        for(int i=79;i>=8;i--)x[i]=x[i-8];
        for(int i=0;i<8;i++){
            uint32_t v=frame[block*8+7-i];
            x[i]=((int16_t)v+(int16_t)(v>>16))/2;
        }
        int folded[16]={0};
        for(unsigned j=0;j<80;j++)folded[j%16]+=prototype[j]*x[j];
        for(int band=0;band<8;band++){
            int64_t sum=0;
            for(int i=0;i<16;i++)sum+=(int64_t)folded[i]*cosines[((i-4)*(2*band+1))&31];
            int sample=sum/(1<<29);
            bands[8*block+band]=sample;
            if(sample>peak)peak=sample;
            if(-sample>peak)peak=-sample;
        }
    }
    /* Shared adaptive scale keeps SNR allocation exactly four bits per band. */
    int scale=0;
    while(scale<15 && peak>=(2<<scale))scale++;
    int range=2<<scale;
    p[0]=0x9c;p[1]=0xf3;p[2]=32;
    memset(p+4,scale*17,4);
    sbc_crc(p);
    for(int i=0;i<128;i+=2){
        int a=(bands[i]+range)*15/(2*range);
        int b=(bands[i+1]+range)*15/(2*range);
        p[8+i/2]=(a<<4)|b;
    }
}
static int sbc_supported(const uint8_t *p,unsigned n){
    while(n>=2){
        if(p[1]+2u>n)return 0;
        if(p[0]==7 && p[1]==6 && !p[2] && !p[3] && (p[4]&0x18)==0x18 &&
           (p[5]&0x16)==0x16 && p[6]<=32 && p[7]>=32)return 1;
        n-=2+p[1];p+=2+p[1];
    }
    return 0;
}
static int bt_stream(Classic *c,Wave *audio){
    av_diag[0].step="AVDTP signaling";
    int rc=bt_channel(c,64,&c->signal);
    if(rc)return rc;
    av_diag[0].step="Discover audio sink";
    if((rc=avdtp(c,1,NULL,0)))return rc;
    uint8_t endpoints[8],sep=0;
    unsigned count=0;
    for(unsigned i=2;i+1<c->answer_len && count<8;i+=2)
        if(!(c->answer[i]&3) && c->answer[i] && c->answer[i+1]==8)
            endpoints[count++]=c->answer[i];
    for(unsigned i=0;i<count;i++){
        if((rc=avdtp(c,2,endpoints+i,1)))return rc;
        if(sbc_supported(c->answer+2,c->answer_len-2)){sep=endpoints[i];break;}
    }
    if(!sep)return -6;
    av_diag[0].step="SBC configuration";
    uint8_t cfg[]={sep,4,1,0,7,6,0,0,0x18,0x16,32,32};
    if((rc=avdtp(c,3,cfg,sizeof cfg)) || (rc=avdtp(c,6,&sep,1)))return rc;
    av_diag[0].step="Audio transport";
    if((rc=bt_channel(c,65,&c->media)) || (rc=avdtp(c,7,&sep,1)))return rc;
    av_diag[0].step="SBC audio";
    SbcFilter filter={0};
    unsigned frames=audio?((uint64_t)audio->frames*375+audio->rate-1)/audio->rate:375;
    int64_t start=pit__uptime_ms();
    for(unsigned i=0;i<frames;i++){
        uint8_t rtp[85]={0x80,96,i>>8,i,0,(i*128)>>16,(i*128)>>8,i*128,84,69,90,90,1};
        if(audio)sbc_pcm(&filter,audio,rtp+13);
        else sbc_test_frame(rtp+13,0);
        if((rc=bt_send(c,c->media,rtp,sizeof rtp)))return rc;
        do{
            if((rc=bt_pump(c)))return rc;
            if(pit__uptime_ms()-start>1000+i*8/3)return -6;
        }while(pit__uptime_ms()-start<(i+1)*8/3);
    }
    if((rc=avdtp(c,9,&sep,1)))return rc;
    return avdtp(c,8,&sep,1);
}
