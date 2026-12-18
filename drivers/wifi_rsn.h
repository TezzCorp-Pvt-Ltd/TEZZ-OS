/* WPA2 PSK and WPA3 SAE, CCMP-128 and BIP-CMAC-128.
 * No key material is persistent. This file is private to wifi.c. */
#include "bearssl.h"

static void erase(void *data, size_t n) {
    volatile uint8_t *p=data;
    while(n--) *p++=0;
}
static int equal(const uint8_t *a,const uint8_t *b,unsigned n) {
    unsigned diff=0;
    for(unsigned i=0;i<n;i++) diff |= a[i]^b[i];
    return diff==0;
}
static unsigned be(const uint8_t *p) { return p[0]*256u+p[1]; }
static unsigned le(const uint8_t *p) { return p[1]*256u+p[0]; }
static void putbe(uint8_t *p,unsigned v) { p[0]=v>>8; p[1]=v; }
static void put16(uint8_t *p,unsigned v) { p[0]=v; p[1]=v>>8; }
static void put32(uint8_t *p,uint32_t v) { put16(p,v); put16(p+2,v>>16); }
static uint64_t number(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    while(n) v=(v<<8)|p[--n];
    return v;
}
static const uint8_t rsn_ie[]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
/* RSN IE for SAE, PMF required + capable, BIP-CMAC-128. */
static const uint8_t sae_ie[]={48,26,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,8,
    0xc0,0,0,0,0,15,172,6,244,1,32};
static int security(const uint8_t *ie,unsigned n) {
    if(n<18 || !equal(ie,rsn_ie+2,6)) return -1;
    unsigned pos=6, psk=0, sae=0, aes=0;
    for(unsigned j=0;j<2;j++) {
        if(n-pos<2) return -1;
        unsigned count=le(ie+pos);
        pos+=2;
        if(!count || count>(n-pos)/4) return -1;
        while(count--) {
            if(!j) aes|=equal(ie+pos,rsn_ie+10,4);
            else {
                psk|=equal(ie+pos,rsn_ie+16,4);
                sae|=equal(ie+pos,sae_ie+16,4);
            }
            pos+=4;
        }
    }
    if(!aes || n-pos==1) return -1;
    unsigned caps=pos==n?0:le(ie+pos);
    if(pos<n) pos+=2;
    if(pos<n) {
        if(n-pos<2 || le(ie+pos)>(n-pos-2)/16) return -1;
        pos+=2+16*le(ie+pos);
        if(pos<n && (n-pos!=4 || !equal(ie+pos,sae_ie+24,4))) return -1;
    }
    if(sae) return (caps&128)?2:-1;
    return psk && !(caps&64)?1:-1;
}

typedef struct {
    br_hmac_key_context prf;
    unsigned round;
    uint8_t u[20], pmk[40], ptk[48], snonce[32], anonce[32], gtk[16];
    uint64_t replay, tx, rx[2][18];
    uint8_t igtk[16], rsnxe[18];
    uint64_t ipn;
    unsigned igtk_id, sae, h2e, xe_len;
    unsigned key_index, started, installed, group_reply;
} Keys;

static void hmac(const br_hmac_key_context *key,const void *data,unsigned n,uint8_t *out,unsigned size) {
    br_hmac_context h;
    br_hmac_init(&h,key,size);
    br_hmac_update(&h,data,n);
    br_hmac_out(&h,out);
    erase(&h,sizeof h);
}
#ifdef WIFI_TEST
static unsigned test_nonce;
#endif
static int nonce(uint8_t *out) {
#ifdef WIFI_TEST
    for(unsigned i=0;i<32;i++) out[i]=i+1+32*(test_nonce%6);
    test_nonce++;
#else
    uint32_t a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
    if(!(c&(1u<<30))) return 0;
    uint64_t last=0;
    for(unsigned i=0;i<4;i++) {
        unsigned char ok;
        uint64_t v;
        int tries=10;
        do { __asm__ volatile("rdrand %0; setc %1":"=&r"(v),"=qm"(ok)::"cc"); } while(!ok && --tries);
        if(!ok || v==0 || v==UINT64_MAX || v==last) return 0;
        memcpy(out+i*8,&v,8);
        last=v;
    }
#endif
    return 1;
}
#include "wifi_sae.h"

/* Slice PBKDF2 across desktop turns before starting firmware association. */
static int derive(Keys *k,const uint8_t *ssid,unsigned n) {
    for(unsigned i=0;i<128 && k->round<8192;i++,k->round++) {
        unsigned block=k->round/4096;
        if(!(k->round%4096)) {
            uint8_t salt[36]={0};
            memcpy(salt,ssid,n);
            salt[n+3]=block+1;
            hmac(&k->prf,salt,n+4,k->u,20);
        } else hmac(&k->prf,k->u,20,k->u,20);
        for(unsigned j=0;j<20;j++) k->pmk[block*20+j]^=k->u[j];
    }
    if(k->round!=8192) return 0;
    erase(&k->prf,sizeof k->prf);
    erase(k->u,sizeof k->u);
    return 1;
}
static void ordered(uint8_t *p,const uint8_t *a,const uint8_t *b,unsigned n) {
    int first=memcmp(a,b,n)<0;
    memcpy(p,first?a:b,n);
    memcpy(p+n,first?b:a,n);
}
static void pair_key(Keys *k,const uint8_t *mac,const uint8_t *ap) {
    uint8_t buf[100]="Pairwise key expansion";
    ordered(buf+23,mac,ap,6);
    ordered(buf+35,k->snonce,k->anonce,32);
    br_hmac_key_context key;
    if(k->sae) {
        kdf256(k->pmk,"Pairwise key expansion",buf+23,76,k->ptk,48);
        return;
    }
    br_hmac_key_init(&key,&br_sha1_vtable,k->pmk,32);
    for(unsigned i=0;i<3;i++) {
        buf[99]=i;
        hmac(&key,buf,sizeof buf,k->ptk+i*20,i==2?8:20);
    }
    erase(&key,sizeof key);
}
/* AES-CMAC, RFC 4493. */
static void cmac(const uint8_t *key,const uint8_t *p,unsigned n,uint8_t *tag) {
    br_aes_ct64_ctrcbc_keys aes;
    uint8_t sub[16]={0}, last[16]={0};
    br_aes_ct64_ctrcbc_init(&aes,key,16);
    br_aes_ct64_ctrcbc_mac(&aes,sub,last,16);
    uint8_t chain[16]={0};
    unsigned full=n?(n-1)&~15u:0;
    if(full) br_aes_ct64_ctrcbc_mac(&aes,chain,p,full);
    memcpy(last,p+full,n-full);
    if(n-full<16) last[n-full]=128;
    for(unsigned j=0;j<1+(n-full<16);j++) {
        unsigned carry=0;
        for(int i=15;i>=0;i--) {
            unsigned v=sub[i]*2+carry;
            sub[i]=v; carry=v>>8;
        }
        sub[15]^=0x87u*(uint8_t)carry;
    }
    for(unsigned i=0;i<16;i++) last[i]^=sub[i];
    br_aes_ct64_ctrcbc_mac(&aes,chain,last,16);
    memcpy(tag,chain,16);
    erase(chain,sizeof chain);
    erase(&aes,sizeof aes); erase(last,16); erase(sub,16);
}
static void mic(Keys *k,const uint8_t *m,unsigned n,uint8_t *out) {
    if(k->sae) { cmac(k->ptk,m,n,out); return; }
    br_hmac_key_context key;
    br_hmac_key_init(&key,&br_sha1_vtable,k->ptk,16);
    hmac(&key,m,n,out,16);
    erase(&key,sizeof key);
}
/* RFC 3394, RFC 5649 padding is not used for RSN key data. */
static int unwrap(const uint8_t *key,uint8_t *buf,unsigned n) {
    if(n<24 || n%8) return 0;
    br_aes_ct64_cbcdec_keys aes;
    br_aes_ct64_cbcdec_init(&aes,key,16);
    unsigned blocks=n/8-1;
    for(unsigned t=6*blocks;t;t--) {
        uint8_t iv[16]={0}, b[16];
        uint8_t *r=buf+8*(1+(t-1)%blocks);
        memcpy(b,buf,8);
        b[7]^=t;
        b[6]^=t>>8;
        memcpy(b+8,r,8);
        br_aes_ct64_cbcdec_run(&aes,iv,b,16);
        memcpy(buf,b,8);
        memcpy(r,b+8,8);
        erase(b,sizeof b);
    }
    erase(&aes,sizeof aes);
    return number(buf,8)==UINT64_C(0xa6a6a6a6a6a6a6a6);
}
static int install(Keys *k,uint8_t *p,unsigned n,const uint8_t *rsn,unsigned rlen,uint64_t rsc) {
    int renewal=k->installed;
    if(!unwrap(k->ptk+16,p,n)) return 0;
    int seen=0;
    const uint8_t *gtk=NULL,*igtk=NULL;
    int xe=0;
    for(unsigned i=8;i+2<=n;) {
        unsigned len=p[i+1]+2;
        if(len>n-i) return 0;
        if(p[i]==48) {
            if(seen || len!=rlen || !equal(p+i,rsn,len)) return 0;
            seen=1;
        }
        if(k->sae && p[i]==244) {
            if(xe || len!=k->xe_len || !equal(p+i,k->rsnxe,len)) return 0;
            xe=1;
        }
        if(k->sae && p[i]==221 && len>=6 && number(p+i+2,4)==0x09ac0f00) {
            if(igtk || len!=30) return 0;
            igtk=p+i+6;
        }
        if(p[i]==221 && len>=6 && equal(p+i+2,(const uint8_t *)"\x00\x0f\xac\x01",4)) {
            if(gtk || len!=24) return 0;
            gtk=p+i+6;
        }
        i+=len;
    }
    if((!renewal && !seen) || !gtk || !(gtk[0]&3)) return 0;
    if(k->sae) {
        if(!renewal && (!igtk || (!!k->xe_len!=xe))) return 0;
        if(igtk) {
            if(le(igtk)!=4 && le(igtk)!=5) return 0;
            k->igtk_id=le(igtk);
            if(!renewal || !equal(k->igtk,igtk+8,16)) {
                k->ipn=number(igtk+2,6);
                memcpy(k->igtk,igtk+8,16);
            }
        }
    }
    k->key_index=gtk[0]&3;
    if(renewal && equal(k->gtk,gtk+2,16)) return 1;
    memcpy(k->gtk,gtk+2,16);
    for(unsigned i=0;i<17;i++) k->rx[1][i]=rsc;
    k->installed=1;
    erase(k->pmk,sizeof k->pmk);
    return 1;
}
/* Returns the outgoing message number. A retransmitted M3 can only
 * reissue M4, never reset CCMP packet numbers or reinstall a key. */
static int handshake(Keys *k,const uint8_t *mac,const uint8_t *ap,const uint8_t *rsn,
                     unsigned rlen,uint8_t *m,unsigned n,uint8_t *out) {
    if(n<99 || n>1024 || (m[0]<1 || m[0]>3) || m[1]!=3 || be(m+2)!=n-4 ||
       m[4]!=2 || be(m+97)!=n-99 || be(m+7)!=16) return 0;
    unsigned flags=be(m+5);
    uint64_t rc=0;
    for(unsigned i=9;i<17;i++) rc=(rc<<8)|m[i];
    if(k->started && rc<k->replay) return 0;
    unsigned ver=k->sae?0:2;
    int first=flags==(0x88|ver);
    int group=flags==(0x1380|ver);
    if(first) {
        if(k->installed || (k->started && !equal(k->anonce,m+17,32))) return 0;
        if(!k->started) {
            memcpy(k->anonce,m+17,32);
            pair_key(k,mac,ap);
            k->started=1;
        }
    } else {
        if(group) {
            if(!k->installed || (rc==k->replay && !k->group_reply)) return 0;
        } else if(flags!=(0x13c8|ver) || !k->started || k->group_reply || (!k->installed && rc<=k->replay) ||
           !equal(m+17,k->anonce,32)) return 0;
        uint8_t received[16], tag[16];
        memcpy(received,m+81,16);
        memset(m+81,0,16);
        mic(k,m,n,tag);
        if(!equal(received,tag,16)) return 0;
        if(!k->installed || (group && rc>k->replay)) {
            int ok=install(k,m+99,n-99,rsn,rlen,number(m+65,6));
            erase(m+99,n-99);
            if(!ok) return 0;
        }
    }
    k->group_reply=group;
    k->replay=rc;
    unsigned len=first?(k->sae?28+3*k->h2e:sizeof rsn_ie):0;
    memset(out,0,99+len);
    out[0]=m[0]; out[1]=3; putbe(out+2,95+len); out[4]=2;
    putbe(out+5,(first?0x108:group?0x300:0x308)|ver);
    memcpy(out+9,m+9,8);
    if(first) {
        memcpy(out+17,k->snonce,32);
        putbe(out+97,len);
        memcpy(out+99,k->sae?sae_ie:rsn_ie,len);
    }
    mic(k,out,99+len,out+81);
    return first?2:group?6:4;
}
/* Input contains a reserved eight-byte CCMP header and eight-byte tag.
 * Only unfragmented three-address frames reach this routine. */
static int ccmp(Keys *k,uint8_t *f,unsigned hdr,unsigned n,int encrypt) {
    uint8_t *iv=f+hdr, aad[24], nonce_bytes[13];
    unsigned group=(f[4]&1), tid=hdr==26?(f[24]&15):16;
    int mgmt=!(f[0]&12);
    if(mgmt) tid=17;
    uint64_t pn;
    if(!k->installed || n<hdr+16) return 0;
    if(encrypt) {
        if(k->tx>=UINT64_C(0xffffffffffff)) return 0;
        pn=++k->tx;
        put16(iv,pn); iv[2]=0; iv[3]=32; put32(iv+4,pn>>16);
    } else {
        if(iv[2] || iv[3]!=(32|(group?k->key_index<<6:0))) return 0;
        pn=le(iv)|(number(iv+4,4)<<16);
        if(pn<=k->rx[group][tid]) return 0;
    }
    nonce_bytes[0]=mgmt?16:tid&15;
    memcpy(nonce_bytes+1,f+10,6);
    for(unsigned i=0;i<6;i++) nonce_bytes[7+i]=pn>>(40-8*i);
    aad[0]=mgmt?f[0]:f[0]&0x8f; aad[1]=f[1]&0xc7;
    memcpy(aad+2,f+4,18);
    aad[20]=f[22]&15; aad[21]=0; aad[22]=tid&15; aad[23]=0;
    br_aes_ct64_ctrcbc_keys aes;
    br_ccm_context ctx;
    br_aes_ct64_ctrcbc_init(&aes,group?k->gtk:k->ptk+32,16);
    br_ccm_init(&ctx,&aes.vtable);
    unsigned bytes=n-hdr-16;
    br_ccm_reset(&ctx,nonce_bytes,13,hdr-2,bytes,8);
    br_ccm_aad_inject(&ctx,aad,hdr-2);
    br_ccm_flip(&ctx);
    br_ccm_run(&ctx,encrypt,iv+8,bytes);
    if(encrypt) br_ccm_get_tag(&ctx,iv+8+bytes);
    int ok=encrypt || br_ccm_check_tag(&ctx,iv+8+bytes);
    if(ok && !encrypt) k->rx[group][tid]=pn;
    erase(&ctx,sizeof ctx);
    erase(&aes,sizeof aes);
    return ok;
}
