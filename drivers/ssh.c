/* Single-session, locally paired SSH-2 diagnostic service. RFC 4252-4254,
 * 5656 and OpenSSH AES-GCM. No password, forwarding or shell execution.
 * Called synchronously from the desktop network loop. */
#include <stdint.h>
#include <string.h>
#include "bearssl.h"
#define ABI __attribute__((ms_abi))
extern int64_t ABI shell__ssh_report(int64_t,int64_t,int64_t);
extern void tezz_nic_mac(uint8_t *);
extern int tezz_nic_send(const uint8_t *,unsigned);
extern void (*tezz_local_listener)(const uint8_t *,unsigned);
#define PORT 2222
#define CURVE BR_EC_secp256r1
#define HOST "ecdsa-sha2-nistp256"
#define ID "SSH-2.0-TEZZOS"
#define KEX "ecdh-sha2-nistp256"
#define AES "aes128-gcm@openssh.com"
#define HELP "Read-only diagnostics\r\nreport version uptime net wifi battery mem gpuinfo lscpu lspci lsblk usb help exit\r\nLocal ssh share enables get NAME, put NAME TEXT, replace NAME TEXT under /home/share\r\n"

typedef uint8_t Byte;
typedef uint32_t U32;
typedef struct { const Byte *p; unsigned n; } Slice;
typedef struct { Slice left; int bad; } Reader;
typedef struct { Byte *p; unsigned n,cap; int bad; } Writer;
#define BUF(a) (Writer){a,0,sizeof(a),0}
#define VIEW(w) (Slice){(w).p,(w).n}
#define TEXT(s) (Slice){(const Byte *)(s),sizeof(s)-1}
static void clear(void *p,unsigned n) {
    volatile Byte *v=p;
    while(n--) *v++=0;
}
static unsigned u16(const Byte *p) { return (p[0]<<8)|p[1]; }
static U32 u32(const Byte *p) { return ((U32)u16(p)<<16)|u16(p+2); }
static void set16(Byte *p,unsigned x) { p[0]=x>>8; p[1]=x; }
static void set32(Byte *p,U32 x) { set16(p,x>>16); set16(p+2,x); }
static Slice take(Reader *r,unsigned n) {
    if(r->bad || n>r->left.n) { r->bad=1; return TEXT(""); }
    Slice s={r->left.p,n};
    r->left.p+=n; r->left.n-=n;
    return s;
}
static U32 integer(Reader *r) { Slice s=take(r,4); return s.n?u32(s.p):0; }
static Byte octet(Reader *r) { return *take(r,1).p; }
static Slice string(Reader *r) { unsigned n=integer(r); return take(r,n); }
static int done(Reader *r) { return !r->bad && !r->left.n; }
static int same(Slice a,const char *b) { return a.n==strlen(b) && !memcmp(a.p,b,a.n); }
static void add(Writer *w,const void *p,unsigned n) {
    if(w->bad || n>w->cap-w->n) { w->bad=1; return; }
    memcpy(w->p+w->n,p,n); w->n+=n;
}
static void byte(Writer *w,Byte v) { add(w,&v,1); }
static void num(Writer *w,U32 v) { Byte p[4]; set32(p,v); add(w,p,4); }
static void blob(Writer *w,const void *p,unsigned n) { num(w,n); add(w,p,n); }
static void text(Writer *w,const char *s) { blob(w,s,strlen(s)); }
static void mpint(Writer *w,const Byte *p) {
    unsigned n=32;
    while(n && !*p) { p++; n--; }
    int pad=n && (*p&128);
    num(w,n+pad);
    if(pad) byte(w,0);
    add(w,p,n);
}
static int scalar(Reader *r,Byte *p) {
    Slice s=string(r);
    if(!s.n || (s.p[0]&128)) return 0;
    if(!s.p[0]) {
        if(s.n<2 || !(s.p[1]&128)) return 0;
        s.p++; s.n--;
    }
    if(s.n>32) return 0;
    memset(p,0,32); memcpy(p+32-s.n,s.p,s.n);
    return 1;
}
typedef struct { br_aes_ct64_ctr_keys aes; Byte iv[12]; } Cipher;
enum Stage { BANNER,KEXINIT,ECDH,NEWKEYS,SERVICE,AUTH,APPROVAL,CHANNEL,SESSION,INTERACTIVE,CLOSED };
static struct {
    br_hmac_drbg_context rng;
    Byte key[32],host[104],client[104],mac[6];
    uint64_t expires; /* 0 off, UINT64_MAX local development mode */
    U32 ip,mask;
    int paired,sharing;
} server;
static struct {
    Byte mac[6],rx[16384],tx[32768],key[104],hash[32],line[512];
    U32 ip,port,send_seq,recv_seq,channel,window,packet;
    unsigned connected,flight,retries,mss,in,out,encrypted,attempts,reviewed,chars,overflow,cr;
    uint64_t deadline,timeout;
    enum Stage stage;
    br_sha256_context transcript;
    Cipher input,output;
} peer;
static uint64_t ticks;
static const br_ec_impl *ec;
static void drop(void) { clear(&peer,sizeof peer); }
static void stop(void) {
    tezz_local_listener=NULL;
    drop(); clear(&server,sizeof server);
}
static void random_bytes(void *p,unsigned n) { br_hmac_drbg_generate(&server.rng,p,n); }
static int seed(void) {
    U32 a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
    if(!(c&(1u<<30))) return 0;
    uint64_t data[8];
    for(unsigned i=0;i<8;i++) {
        Byte ok;
        unsigned tries=10;
        do {
            __asm__ volatile("rdrand %0; setc %1":"=&r"(data[i]),"=qm"(ok)::"cc");
        } while(!ok && --tries);
        if(!ok || !data[i] || data[i]==UINT64_MAX || (i && data[i]==data[i-1])) {
            clear(data,sizeof data); return 0;
        }
    }
    br_hmac_drbg_init(&server.rng,&br_sha256_vtable,data,sizeof data);
    clear(data,sizeof data);
    return 1;
}
static int keypair(Byte *key,Byte *q) {
    size_t n;
    const Byte *order=ec->order(CURVE,&n);
    if(n!=32) return 0;
    for(int i=0;i<8;i++) {
        random_bytes(key,32);
        if(memcmp(key,order,32)<0 && memcmp(key,(Byte[32]){0},32))
            return ec->mulgen(q,key,32,CURVE)==65;
    }
    return 0;
}
static void hash_string(br_sha256_context *h,Slice s) {
    Byte len[4]; set32(len,s.n);
    br_sha256_update(h,len,4); br_sha256_update(h,s.p,s.n);
}
static void digest(const void *p,unsigned n,Byte *out) {
    br_sha256_context h;
    br_sha256_init(&h); br_sha256_update(&h,p,n); br_sha256_out(&h,out);
}
static void fingerprint(const Byte *key,char *out) {
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    Byte hash[32]; digest(key,104,hash);
    U32 v=0; unsigned bits=0;
    for(int i=0;i<32;i++) {
        v=(v<<8)|hash[i]; bits+=8;
        while(bits>=6) { bits-=6; *out++=alphabet[(v>>bits)&63]; }
    }
    *out++=alphabet[(v<<(6-bits))&63]; *out=0;
}
static int crypt_packet(Cipher *c,Byte *p,unsigned n,int send) {
    br_gcm_context g;
    br_gcm_init(&g,&c->aes.vtable,br_ghash_ctmul64);
    br_gcm_reset(&g,c->iv,12);
    br_gcm_aad_inject(&g,p,4);
    br_gcm_flip(&g);
    br_gcm_run(&g,send,p+4,n);
    if(send) br_gcm_get_tag(&g,p+4+n);
    else if(!br_gcm_check_tag(&g,p+4+n)) return 0;
    for(int i=11;i>=4;i--) if(++c->iv[i]) break;
    return 1;
}
static int packet(Writer *w) {
    unsigned block=peer.encrypted?16:8;
    unsigned pad=4+(block-((w->n+5+(peer.encrypted?0:4))%block))%block;
    unsigned n=w->n+1+pad,total=4+n+(peer.encrypted?16:0);
    if(w->bad || !w->n || total>sizeof peer.tx-peer.out) return 0;
    Byte *p=peer.tx+peer.out;
    set32(p,n); p[4]=pad; memcpy(p+5,w->p,w->n);
    random_bytes(p+5+w->n,pad);
    if(peer.encrypted) crypt_packet(&peer.output,p,n,1);
    peer.out+=total;
    return 1;
}
static int simple(Byte id) {
    Writer w={&id,1,1,0};
    return packet(&w);
}

static Byte server_offer[400];
static unsigned offer_len;
static int offer(Slice version) {
    Byte buf[400],cookie[16]; Writer w=BUF(buf);
    random_bytes(cookie,16);
    byte(&w,20); add(&w,cookie,16);
    text(&w,KEX ",kex-strict-s-v00@openssh.com");
    text(&w,HOST);
    text(&w,AES); text(&w,AES);
    text(&w,"hmac-sha2-256"); text(&w,"hmac-sha2-256");
    text(&w,"none"); text(&w,"none"); text(&w,""); text(&w,"");
    byte(&w,0); num(&w,0);
    br_sha256_init(&peer.transcript);
    hash_string(&peer.transcript,version);
    hash_string(&peer.transcript,TEXT(ID));
    peer.stage=KEXINIT;
    // Hash I_S after I_C. Keep the exact KEXINIT including the cookie.
    if(!packet(&w)) return 0;
    memcpy(server_offer,w.p,w.n); offer_len=w.n;
    return 1;
}
static int contains(Slice list,const char *name) {
    for(unsigned i=0,j=0;i<=list.n;i++) {
        if(i==list.n || list.p[i]==',') {
            if(same((Slice){list.p+j,i-j},name)) return 1;
            j=i+1;
        }
    }
    return 0;
}
static int negotiate(Reader *r,Slice msg) {
    take(r,16);
    if(!contains(string(r),KEX) || !contains(string(r),HOST)) return 0;
    for(int i=0;i<2;i++) if(!contains(string(r),AES)) return 0;
    string(r); string(r);
    for(int i=0;i<2;i++) if(!contains(string(r),"none")) return 0;
    string(r); string(r);
    if(octet(r) || integer(r) || !done(r)) return 0;
    hash_string(&peer.transcript,msg);
    hash_string(&peer.transcript,(Slice){server_offer,offer_len});
    peer.stage=ECDH;
    return 1;
}
static int exchange(Reader *r) {
    Slice point=string(r);
    if(!done(r) || point.n!=65 || point.p[0]!=4) return 0;
    Byte pub[65],shared[65],secret[32],k[37],hash[32],sig[64],parts[74],encoded[110],buf[360];
    memcpy(shared,point.p,65);
    int ok=keypair(secret,pub) && ec->mul(shared,65,secret,32,CURVE);
    clear(secret,sizeof secret);
    if(!ok) { clear(shared,sizeof shared); return 0; }
    Writer key=BUF(k);
    mpint(&key,shared+1); clear(shared,sizeof shared);
    hash_string(&peer.transcript,(Slice){server.host,sizeof server.host});
    hash_string(&peer.transcript,point);
    hash_string(&peer.transcript,(Slice){pub,65});
    br_sha256_update(&peer.transcript,k,key.n);
    br_sha256_out(&peer.transcript,peer.hash);
    clear(&peer.transcript,sizeof peer.transcript);
    for(Byte i='A';i<='D';i++) {
        br_sha256_context h;
        br_sha256_init(&h);
        br_sha256_update(&h,k,key.n); br_sha256_update(&h,peer.hash,32);
        br_sha256_update(&h,&i,1); br_sha256_update(&h,peer.hash,32);
        br_sha256_out(&h,hash); clear(&h,sizeof h);
        Cipher *c=(i=='A'||i=='C')?&peer.input:&peer.output;
        if(i<'C') memcpy(c->iv,hash,12);
        else br_aes_ct64_ctr_init(&c->aes,hash,16);
    }
    clear(k,sizeof k);
    digest(peer.hash,32,hash);
    br_ec_private_key sk={CURVE,server.key,32};
    if(br_ecdsa_i31_sign_raw(ec,&br_sha256_vtable,hash,&sk,sig)!=64) return 0;
    Writer raw=BUF(parts),signature=BUF(encoded),w=BUF(buf);
    mpint(&raw,sig); mpint(&raw,sig+32);
    text(&signature,HOST); blob(&signature,parts,raw.n);
    byte(&w,31); blob(&w,server.host,sizeof server.host);
    blob(&w,pub,65); blob(&w,encoded,signature.n);
    peer.stage=NEWKEYS;
    return !raw.bad && !signature.bad && packet(&w) && simple(21);
}
static int key_ok(void) {
    Byte buf[160]; Writer w=BUF(buf);
    byte(&w,60); text(&w,HOST); blob(&w,peer.key,sizeof peer.key);
    peer.stage=AUTH;
    return packet(&w);
}
static int denied(void) {
    Byte buf[32]; Writer w=BUF(buf);
    byte(&w,51); text(&w,"publickey"); byte(&w,0);
    return packet(&w);
}
static int authenticate(Reader *r,Slice msg) {
    if(++peer.attempts>6 || !same(string(r),"tezz") || !same(string(r),"ssh-connection")) return denied();
    if(!same(string(r),"publickey")) return denied();
    Byte signed_req=octet(r);
    if(signed_req>1 || !same(string(r),HOST)) return denied();
    Slice key=string(r);
    if(key.n!=104 || memcmp(key.p,server.host,39) || key.p[39]!=4) return denied();
    if(!signed_req) {
        if(!done(r)) return 0;
        if(server.paired && memcmp(server.client,key.p,104)) return denied();
        memcpy(peer.key,key.p,104);
        if(server.paired) return key_ok();
        peer.stage=APPROVAL;
        peer.deadline=ticks+90000;
        return 1;
    }
    if(!server.paired || memcmp(key.p,server.client,104)) return denied();
    unsigned prefix=msg.n-r->left.n;
    Reader sig={string(r),0};
    if(!done(r) || !same(string(&sig),HOST)) return 0;
    Reader parts={string(&sig),0};
    Byte raw[64],hash[32];
    if(!done(&sig) || !scalar(&parts,raw) || !scalar(&parts,raw+32) || !done(&parts)) return 0;
    br_sha256_context h;
    br_sha256_init(&h); hash_string(&h,(Slice){peer.hash,32});
    br_sha256_update(&h,msg.p,prefix); br_sha256_out(&h,hash);
    br_ec_public_key pk={CURVE,server.client+39,65};
    if(!br_ecdsa_i31_vrfy_raw(ec,hash,32,&pk,raw,64)) return denied();
    peer.stage=CHANNEL;
    return simple(52);
}

static int channel_status(Byte id) {
    Byte buf[5]; Writer w=BUF(buf);
    byte(&w,id); num(&w,peer.channel);
    return packet(&w);
}
static int output(const void *p,unsigned n) {
    Byte buf[8208]; Writer w=BUF(buf);
    if(!n) return 1;
    if(n>peer.window || n>peer.packet) return 0;
    byte(&w,94); num(&w,peer.channel); blob(&w,p,n);
    peer.window-=n;
    return packet(&w);
}
static int finish(unsigned status) {
    Byte buf[32]; Writer w=BUF(buf);
    byte(&w,98); num(&w,peer.channel); text(&w,"exit-status"); byte(&w,0); num(&w,status);
    peer.stage=CLOSED;
    return packet(&w) && channel_status(96) && channel_status(97);
}
extern int64_t ABI vfs__vfs_resolve_path(const char *);
extern int64_t ABI vfs__vfs_mkdir(const char *);
extern int64_t ABI vfs__vfs_write_file(const char *,const char *);
extern const char *ABI vfs__vfs_read_file(const char *);
extern int64_t ABI vfs__listable(int64_t);
extern int64_t ABI vfs__readable_file(int64_t);
extern int64_t ABI vfs__node_size(int64_t);
extern int64_t ABI vfs__node_type(int64_t);
extern int64_t ABI vfs__node_first_child(int64_t);
extern int64_t ABI vfs__node_next_sibling(int64_t);
#define SHARE "/home/share"
static int transfer(Slice args,int mode,int interactive) {
    char path[sizeof(SHARE "/")+31]=SHARE "/";
    static char data[4097];
    unsigned n=0;
    const char *error="Invalid name or text. Limit 4096 ASCII bytes.\r\n";
    if(!server.sharing || !server.paired) {
        error="File sharing disabled.\r\n"; goto fail;
    }
    while(n<args.n && args.p[n]!=' ') {
        Byte c=args.p[n];
        if(n>=31 || !(('a'<=c && c<='z') || ('A'<=c && c<='Z') ||
            ('0'<=c && c<='9') || c=='-' || c=='_' || (n && c=='.'))) goto fail;
        path[sizeof(SHARE)+n++]=c;
    }
    if(!n || (mode ? n==args.n : n!=args.n)) goto fail;
    int64_t dir=vfs__vfs_resolve_path(SHARE);
    int64_t node=vfs__vfs_resolve_path(path);
    if(dir<=0 || vfs__node_type(dir)!=2 || !vfs__listable(dir) || (mode==1 ? node>=0 : node<0 || vfs__node_type(node)!=1)) {
        error="Check file name and operation.\r\n"; goto fail;
    }
    if(mode==1) {
        unsigned count=0;
        for(int64_t i=vfs__node_first_child(dir);i>=0;i=vfs__node_next_sibling(i))
            if(++count>=16) { error="Share full.\r\n"; goto fail; }
    }
    Slice body;
    if(mode) body=(Slice){args.p+n+1,args.n-n-1};
    else {
        if(!vfs__readable_file(node)) { error="Read denied.\r\n"; goto fail; }
        body.p=(const Byte *)vfs__vfs_read_file(path);
        body.n=(unsigned)vfs__node_size(node);
        if(body.n!=strlen((const char *)body.p)) goto fail;
    }
    if(body.n>sizeof data-1) goto fail;
    for(unsigned i=0;i<body.n;i++) {
        Byte c=body.p[i];
        if((c<32 && c!=10 && c!=9 && c!=13) || c>126) goto fail;
    }
    if(mode) {
        memcpy(data,body.p,body.n);
        data[body.n]=0;
        int64_t written=vfs__vfs_write_file(path,data);
        clear(data,body.n+1);
        if(written!=body.n) { error="Write failed.\r\n"; goto fail; }
        const char *ok="Written. Use local sync for persistent home.\r\n";
        if(!output(ok,strlen(ok))) return 0;
    } else if(!output(body.p,body.n)) return 0;
    return interactive?output("\r\ntezz> ",8):finish(0);
fail:
    if(!output(error,strlen(error))) return 0;
    return interactive?output("tezz> ",6):finish(1);
}
static int report(Slice line,int interactive) {
    if(line.n>=4 && !memcmp(line.p,"get ",4))
        return transfer((Slice){line.p+4,line.n-4},0,interactive);
    if(line.n>=4 && !memcmp(line.p,"put ",4))
        return transfer((Slice){line.p+4,line.n-4},1,interactive);
    if(line.n>=8 && !memcmp(line.p,"replace ",8))
        return transfer((Slice){line.p+8,line.n-8},2,interactive);
    static const char *const names[]={
        "help","report","version","uptime","net","wifi","battery","mem",
        "gpuinfo","lscpu","lspci","lsblk","usb"
    };
    const unsigned count=sizeof names/sizeof names[0];
    static Byte result[8192];
    unsigned id=0;
    while(id<count && !same(line,names[id])) id++;
    if(same(line,"exit") || same(line,"quit")) return finish(0);
    if(id==count || !id) {
        if(!output(HELP,sizeof HELP-1)) return 0;
    } else {
        int64_t n=shell__ssh_report(id,(intptr_t)result,sizeof result);
        if(n<0 || n>(int64_t)sizeof result || !output(result,(unsigned)n)) return 0;
    }
    return interactive?output("tezz> ",6):finish(id==count?127:0);
}
static int terminal(Slice data) {
    // Bound echo and command amplification per packet.
    if(data.n>256) return 0;
    Byte echo[768]; unsigned n=0;
    for(unsigned i=0;i<data.n;i++) {
        Byte c=data.p[i];
        if(c==10 && peer.cr) { peer.cr=0; continue; }
        peer.cr=c==13;
        if(c==4) return finish(0);
        if(c==10 || c==13) {
            echo[n++]=13; echo[n++]=10;
            if(!output(echo,n) || !report((Slice){peer.line,peer.overflow?0:peer.chars},1)) return 0;
            n=peer.chars=peer.overflow=0;
            if(peer.stage==CLOSED) return 1;
        } else if((c==8 || c==127) && peer.chars) {
            peer.chars--; echo[n++]=8; echo[n++]=' '; echo[n++]=8;
        } else if(c>=32 && c<=126 && peer.chars<sizeof peer.line) {
            peer.line[peer.chars++]=c; echo[n++]=c;
        } else peer.overflow=1;
    }
    return output(echo,n);
}
static int request(Reader *r) {
    Slice name=string(r);
    int reply=octet(r);
    int shell=same(name,"shell"),exec=same(name,"exec");
    if(r->bad) return 0;
    if(peer.stage!=SESSION || (!shell && !exec && !same(name,"pty-req")))
        return !reply || channel_status(100);
    Slice cmd=exec?string(r):TEXT("help");
    if((exec || shell) && !done(r)) return 0;
    if(reply && !channel_status(99)) return 0;
    if(shell) peer.stage=INTERACTIVE;
    return (!exec && !shell) || report(cmd,shell);
}
static int handle(Slice msg) {
    Reader r={msg,0};
    Byte id=octet(&r),buf[48];
    Writer w=BUF(buf);
    if(r.bad || id==1) return 0;
    if(peer.stage==KEXINIT) return id==20 && negotiate(&r,msg);
    if(peer.stage==ECDH) return id==30 && exchange(&r);
    if(peer.stage==NEWKEYS) {
        if(id!=21 || !done(&r)) return 0;
        peer.encrypted=1; peer.stage=SERVICE;
        return 1;
    }
    if(id==2 || id==4) return 1;
    if(peer.stage==SERVICE) {
        if(id!=5 || !same(string(&r),"ssh-userauth") || !done(&r)) return 0;
        byte(&w,6); text(&w,"ssh-userauth"); peer.stage=AUTH;
        return packet(&w);
    }
    if(peer.stage==AUTH) return id==50 && authenticate(&r,msg);
    if(peer.stage==APPROVAL) return 0;
    if(id==80) {
        string(&r); int reply=octet(&r);
        return !r.bad && (!reply || simple(82));
    }
    if(peer.stage==CHANNEL) {
        if(id!=90 || !same(string(&r),"session")) return 0;
        peer.channel=integer(&r); peer.window=integer(&r); peer.packet=integer(&r);
        if(!done(&r) || peer.packet<8192) return 0;
        byte(&w,91); num(&w,peer.channel); num(&w,0); num(&w,65536); num(&w,8192);
        peer.stage=SESSION;
        return packet(&w);
    }
    if(integer(&r)!=0 || r.bad) return 0;
    if(peer.stage==CLOSED) return id==96 || id==97 || id==93;
    if(id==98) return request(&r);
    if(id==96 || id==97) return finish(0);
    if(id==93) {
        U32 more=integer(&r);
        if(!done(&r) || more>UINT32_MAX-peer.window) return 0;
        peer.window+=more;
        return 1;
    }
    if(id!=94 || peer.stage!=INTERACTIVE) return 0;
    Slice input=string(&r);
    if(!done(&r) || !terminal(input)) return 0;
    if(peer.stage==CLOSED) return 1;
    byte(&w,93); num(&w,peer.channel); num(&w,input.n);
    return packet(&w);
}
static int consume(void) {
    Byte *p=peer.rx;
    while(peer.in) {
        unsigned total;
        if(peer.stage==BANNER) {
            unsigned i=0;
            while(i<peer.in && p[i]!=10) i++;
            if(i>=255) return 0;
            if(i==peer.in) break;
            if(i<10 || memcmp(p,"SSH-2.0-",8) || p[i-1]!=13 || !offer((Slice){p,i-1})) return 0;
            total=i+1;
        } else {
            if(peer.in<4) break;
            U32 n=u32(p);
            if(n<6 || n>sizeof peer.rx-20 || (peer.encrypted?(n%16):((4+n)%8))) return 0;
            total=n+4+(peer.encrypted?16:0);
            if(peer.in<total) break;
            if(peer.encrypted && !crypt_packet(&peer.input,p,n,0)) return 0;
            if(p[4]<4 || p[4]+2u>n || !handle((Slice){p+5,n-p[4]-1})) return 0;
        }
        peer.in-=total;
        memmove(p,p+total,peer.in);
    }
    return 1;
}

/* One outstanding TCP segment. Only process in-order data, and always
 * retransmit the queued ciphertext rather than encrypting it again. */
static U32 sum(U32 v,const Byte *p,unsigned n) {
    while(n>=2) { v+=u16(p); p+=2; n-=2; }
    if(n) v+=*p<<8;
    while(v>>16) v=(v&65535)+(v>>16);
    return v;
}
static void send_segment(Byte flags,unsigned len) {
    Byte frame[1100]={0},*ip=frame+14,*tcp=ip+20;
    unsigned header=(flags&2)?24:20;
    memcpy(frame,peer.mac,6); memcpy(frame+6,server.mac,6); set16(frame+12,0x0800);
    ip[0]=0x45; set16(ip+2,20+header+len); ip[6]=64; ip[8]=64; ip[9]=6;
    set32(ip+12,server.ip); set32(ip+16,peer.ip);
    set16(ip+10,~sum(0,ip,20));
    set16(tcp,PORT); set16(tcp+2,peer.port);
    set32(tcp+4,peer.send_seq+(flags==16?peer.flight:0)); set32(tcp+8,peer.recv_seq);
    tcp[12]=header<<2; tcp[13]=flags; set16(tcp+14,sizeof peer.rx-peer.in);
    if(flags&2) { tcp[20]=2; tcp[21]=4; set16(tcp+22,1024); }
    if(len) memcpy(tcp+header,peer.tx,len);
    set16(tcp+16,~sum(sum(header+len+6,ip+12,8),tcp,header+len));
    tezz_nic_send(frame,34+header+len);
    if(len || (flags&2)) {
        peer.flight=len+!!(flags&2);
        peer.timeout=ticks+500;
    }
}
static void flush(int ack) {
    if(!peer.flight && peer.out) {
        send_segment(24,peer.out>peer.mss?peer.mss:peer.out);
    } else if(ack) send_segment(16,0);
}
static void receive(const Byte *frame,unsigned size) {
    if(size<54 || memcmp(frame,server.mac,6) || u16(frame+12)!=0x800 || (frame[6]&1)) return;
    const Byte *ip=frame+14,*tcp=ip+20;
    unsigned n=u16(ip+2),hdr=tcp[12]>>2&60;
    if(ip[0]!=0x45 || ip[9]!=6 || u32(ip+16)!=server.ip || (u16(ip+6)&0xbfff) ||
       n>size-14 || hdr<20 || n<20+hdr || u16(tcp+2)!=PORT || sum(0,ip,20)!=65535 ||
       sum(sum(n-20+6,ip+12,8),tcp,n-20)!=65535) return;
    U32 src=u32(ip+12),port=u16(tcp),seq=u32(tcp+4),ack=u32(tcp+8);
    Byte flags=tcp[13];
    n-=20+hdr;
    if(!peer.ip) {
        if(!port || (flags&63)!=2 || n || !src || src==server.ip || src>=0xe0000000 ||
           ((src^server.ip)&server.mask) || !(src&~server.mask) || !(~src&~server.mask)) return;
        unsigned mss=536;
        for(unsigned i=20;i<hdr;) {
            unsigned opt=tcp[i++];
            if(!opt) break;
            if(opt==1) continue;
            if(i>=hdr || tcp[i]<2 || tcp[i]-1u>hdr-i) return;
            if(opt==2 && tcp[i]==4) mss=u16(tcp+i+1);
            i+=tcp[i]-1;
        }
        if(mss<256) return;
        peer.mss=mss<1024?mss:1024;
        peer.ip=src; peer.port=port; memcpy(peer.mac,frame+6,6);
        peer.recv_seq=seq+1; random_bytes(&peer.send_seq,4);
        peer.deadline=ticks+5000; send_segment(18,0);
        return;
    }
    if(src!=peer.ip || port!=peer.port || memcmp(peer.mac,frame+6,6)) return;
    if(seq!=peer.recv_seq) {
        if(!(flags&4) && peer.connected) send_segment(16,0);
        return;
    }
    if(flags&4) { drop(); return; }
    if((flags&18)!=16 || ack-peer.send_seq>peer.flight) return;
    if(!peer.connected) {
        if(ack!=peer.send_seq+1) return;
        peer.connected=1; peer.flight=0; peer.send_seq=ack; peer.retries=0;
        memcpy(peer.tx,ID "\r\n",sizeof ID+1); peer.out=sizeof ID+1;
        peer.deadline=ticks+90000;
    } else if(ack!=peer.send_seq) {
        unsigned sent=ack-peer.send_seq;
        peer.flight-=sent; peer.send_seq=ack; peer.out-=sent;
        memmove(peer.tx,peer.tx+sent,peer.out);
        peer.retries=0;
    }
    if(flags&1) {
        peer.recv_seq+=n+1; send_segment(17,0); drop(); return;
    }
    if(n) {
        if(n>sizeof peer.rx-peer.in) { send_segment(16,0); return; }
        memcpy(peer.rx+peer.in,tcp+hdr,n); peer.in+=n; peer.recv_seq+=n;
        if(!consume()) { send_segment(20,0); drop(); return; }
        if(peer.stage>=CHANNEL) peer.deadline=ticks+180000;
    }
    flush(n!=0);
}
int64_t tezz_ssh_step(int64_t now,int64_t addr,int64_t mask) {
    ticks=now;
    Byte mac[6];
    if(server.expires) {
        tezz_nic_mac(mac);
        if(ticks>=server.expires && peer.connected && addr==server.ip &&
           !memcmp(mac,server.mac,6)) send_segment(20,0);
        if(ticks>=server.expires || addr!=server.ip || mask!=server.mask || memcmp(mac,server.mac,6))
            stop();
    }
    server.ip=addr; server.mask=mask;
    if(peer.ip) {
        /* Only a paired interactive shell may wait indefinitely. Half-open,
           pending and closing peers still have to release the single slot. */
        int untimed=server.expires==UINT64_MAX && server.paired && peer.stage==INTERACTIVE;
        if((!untimed && ticks>=peer.deadline) || peer.retries>=6) {
            if(peer.connected) send_segment(20,0);
            drop();
        }
        else if(peer.flight && ticks>=peer.timeout) {
            peer.retries++;
            if(peer.connected) send_segment(24,peer.flight);
            else send_segment(18,0);
        } else flush(0);
    }
    return 0;
}
const char *ABI tezz_ssh_control(int64_t action) {
    static char status[384];
    if(action==3) {
        if(peer.connected) send_segment(20,0);
        stop();
    }
    if((action==1 || action==6) && !server.expires) {
        U32 hosts=~server.mask;
        if(!server.ip || !server.mask || hosts<3 || (hosts&(hosts+1)))
            return "SSH needs a local IPv4 address and netmask. Run net.";
        ec=br_ec_p256_m64_get();
        Byte pub[65];
        if(!ec || !seed() || !keypair(server.key,pub)) {
            stop(); return "SSH unavailable. Hardware randomness or P-256 failed.";
        }
        Writer w=BUF(server.host);
        text(&w,HOST); text(&w,"nistp256"); blob(&w,pub,65);
        if(w.bad || w.n!=104) { stop(); return "SSH host key error."; }
        tezz_nic_mac(server.mac);
        server.expires=action==6?UINT64_MAX:ticks+900000;
        tezz_local_listener=receive;
    }
    if(!server.expires) return "SSH off. Use ssh on after connecting to a trusted LAN.";
    if(action==6 && server.expires!=UINT64_MAX)
        return "Timed SSH active. Run ssh off, then ssh dev to pair again.";
    if(action==1 && server.expires==UINT64_MAX)
        return "Untimed SSH active. Run ssh off, then ssh on for timed access.";
    if(action==5) { server.sharing=0; return "SSH file sharing disabled."; }
    if(action==4) {
        if(!server.paired) return "Approve a client key first.";
        int64_t dir=vfs__vfs_resolve_path(SHARE);
        if(dir<0) dir=vfs__vfs_mkdir(SHARE);
        if(dir<=0 || vfs__node_type(dir)!=2 || !vfs__listable(dir)) return "Cannot open /home/share.";
        server.sharing=1;
        return "SSH read/write enabled in /home/share. Revoke with ssh unshare.";
    }
    if(action==2) {
        if(peer.stage!=APPROVAL || !peer.reviewed)
            return "Run ssh and verify the pending client fingerprint first.";
        memcpy(server.client,peer.key,104); server.paired=1;
        if(!key_ok()) { stop(); return "SSH pairing failed. Service stopped."; }
        return server.expires==UINT64_MAX ?
            "SSH key approved. No session timer. Use ssh off to revoke." :
            "SSH key approved for this window. Use ssh off to revoke.";
    }
    char fp[44];
    fingerprint(server.host,fp);
    Writer w={(Byte *)status,0,sizeof status,0};
    #define SHOW(s) add(&w,s,strlen(s))
    SHOW(server.sharing?"SSH read/write in /home/share. Use ssh unshare.":"SSH read-only");
    SHOW(" LAN port 2222, user tezz");
    SHOW(server.expires==UINT64_MAX?", DEV untimed. Stop with ssh off":", 15 min max");
    SHOW("\nHost SHA256:");
    SHOW(fp);
    if(peer.stage==APPROVAL) {
        fingerprint(peer.key,fp); peer.reviewed=1;
        SHOW("\nPending SHA256:"); SHOW(fp);
        SHOW("\nCompare client key before ssh allow.");
    } else if(server.paired) {
        SHOW("\nPaired SHA256:"); fingerprint(server.client,fp); SHOW(fp);
        if(peer.stage>=CHANNEL && peer.stage<CLOSED) { SHOW("\nAuthenticated"); }
    } else { SHOW("\nWaiting for ECDSA P-256. Run ssh to review."); }
    #undef SHOW
    byte(&w,0);
    return w.bad?"SSH status unavailable":status;
}
