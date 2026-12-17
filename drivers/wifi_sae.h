/* WPA3 Personal SAE, group 19. BearSSL handles P-256 point operations
 * and fixed-size field arithmetic. All scalar encodings are big endian. */
#include "inner.h"

typedef struct {
    uint8_t pwe[65], random[32], local[96], peer[96], kck[32];
    uint8_t token[256];
    unsigned token_len, challenges, confirm;
} Sae;

static void sha_mac(const uint8_t *key,unsigned len,const void *p,unsigned n,uint8_t *out) {
    br_hmac_key_context h;
    br_hmac_key_init(&h,&br_sha256_vtable,key,len);
    hmac(&h,p,n,out,32);
    erase(&h,sizeof h);
}

/* IEEE 802.11 KDF-Hash-Length, little endian counter and bit length. */
static void kdf256(const uint8_t *key,const char *label,const void *ctx,unsigned len,
                   uint8_t *out,unsigned size) {
    uint8_t buf[128], tag[32];
    unsigned l=0;
    while(label[l]) l++;
    memcpy(buf+2,label,l);
    memcpy(buf+2+l,ctx,len);
    put16(buf+2+l+len,size*8);
    for(unsigned i=0;i<size;i+=32) {
        put16(buf,1+i/32);
        sha_mac(key,32,buf,4+l+len,tag);
        memcpy(out+i,tag,size-i<32?size-i:32);
    }
    erase(buf,sizeof buf); erase(tag,sizeof tag);
}

static const uint8_t prime[32]={
    0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
};
static const uint8_t order_n[32]={
    0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
    0xbc,0xe6,0xfa,0xad,0xa7,0x17,0x9e,0x84,0xf3,0xb9,0xca,0xc2,0xfc,0x63,0x25,0x51
};
static const uint8_t coef_b[32]={
    0x5a,0xc6,0x35,0xd8,0xaa,0x3a,0x93,0xe7,0xb3,0xeb,0xbd,0x55,0x76,0x98,0x86,0xbc,
    0x65,0x1d,0x06,0xb0,0xcc,0x53,0xb0,0xf6,0x3b,0xce,0x3c,0x3e,0x27,0xd2,0x60,0x4b
};
static const uint8_t sqrt_exp[32]={
    0x3f,0xff,0xff,0xff,0xc0,0x00,0x00,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
};
static const uint8_t inverse_exp[32]={
    0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xfd
};
static const uint8_t b_over_three[32]={
    0x73,0x97,0x67,0x47,0xe3,0x68,0xdb,0xf8,0x3b,0xf9,0x3f,0x1c,0x7c,0xdd,0x82,0x3e,
    0xcc,0x5f,0x02,0x3b,0x44,0x1b,0xe5,0xa7,0x69,0x44,0xbe,0xbf,0x62,0x9b,0x75,0x6e
};
static const uint8_t b_over_thirty[32]={
    0xa5,0x28,0xbd,0x86,0x96,0xbd,0xaf,0x99,0x6c,0x65,0xb9,0x82,0xd9,0x49,0x59,0xd3,
    0x14,0x6f,0xe6,0xa0,0x20,0x69,0x30,0x90,0xbd,0xba,0x13,0x13,0x23,0x75,0xf2,0x24
};
static const uint8_t minus_ten[32]={
    0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xf5
};

typedef uint32_t Num[10]; /* BearSSL i31 header + nine limbs */
static void add_mod(Num a,const Num b,const Num m) {
    br_i31_add(a,b,1);
    br_i31_sub(a,m,1^br_i31_sub(a,m,0));
}
static void sub_mod(Num a,const Num b,const Num m) {
    br_i31_add(a,m,br_i31_sub(a,b,1));
}
static void product(Num a,const Num b,const Num p) {
    Num t;
    memcpy(t,a,sizeof t); br_i31_to_monty(t,p);
    br_i31_montymul(a,t,b,p,1);
    erase(t,sizeof t);
}
static void power_mod(Num a,const uint8_t *exp,const Num p) {
    Num t,u;
    br_i31_modpow(a,exp,32,p,1,t,u);
    erase(t,sizeof t); erase(u,sizeof u);
}
static void reduce_bytes(Num a,const uint8_t *src,unsigned n,const Num m) {
    br_i31_zero(a,m[0]);
    uint32_t acc=0;
    unsigned bits=(31-(8*n)%31)%31;
    for(unsigned i=0;i<n;i++) {
        unsigned need=31-bits;
        if(need<=8) {
            br_i31_muladd_small(a,(acc<<need)|(src[i]>>(8-need)),m);
            bits=8-need;
            acc=src[i]&((1u<<bits)-1);
        } else {
            acc=(acc<<8)|src[i]; bits+=8;
        }
    }
}
static unsigned curve_y(uint8_t *point,const Num x,const Num p,unsigned parity) {
    Num t,y,check,neg;
    memcpy(t,x,sizeof t);
    product(t,x,p); product(t,x,p);
    for(unsigned i=0;i<3;i++) sub_mod(t,x,p);
    br_i31_decode_mod(y,coef_b,32,p); add_mod(t,y,p);
    memcpy(y,t,sizeof y); power_mod(y,sqrt_exp,p);
    memcpy(check,y,sizeof check); product(check,y,p); sub_mod(check,t,p);
    unsigned ok=br_i31_iszero(check);
    br_i31_zero(neg,p[0]); sub_mod(neg,y,p);
    br_ccopy((parity^y[1])&1,y,neg,sizeof y);
    point[0]=4;
    br_i31_encode(point+1,32,x); br_i31_encode(point+33,32,y);
    erase(t,sizeof t); erase(y,sizeof y); erase(neg,sizeof neg); erase(check,sizeof check);
    return ok;
}
/* Simplified SWU for P-256, Z = -10. Evaluate both candidates. */
static int map_p256(uint8_t *point,const uint8_t *wide) {
    Num p,u,t,m,x,x2,one;
    br_i31_decode(p,prime,32); reduce_bytes(u,wide,48,p);
    br_i31_decode_mod(t,minus_ten,32,p); product(t,u,p); product(t,u,p);
    memcpy(m,t,sizeof m); product(m,t,p); add_mod(m,t,p);
    unsigned exceptional=br_i31_iszero(m);
    power_mod(m,inverse_exp,p);
    br_i31_zero(one,p[0]); one[1]=1; add_mod(m,one,p);
    br_i31_decode_mod(x,b_over_three,32,p); product(x,m,p);
    br_i31_decode_mod(x2,b_over_thirty,32,p);
    br_ccopy(exceptional,x,x2,sizeof x);
    memcpy(x2,x,sizeof x); product(x2,t,p);
    uint8_t alt[65];
    unsigned ok=curve_y(point,x,p,u[1]), other=curve_y(alt,x2,p,u[1]);
    br_ccopy(1^ok,point,alt,65);
    erase(alt,sizeof alt); erase(m,sizeof m); erase(u,sizeof u);
    erase(t,sizeof t); erase(x,sizeof x); erase(x2,sizeof x2);
    return ok|other;
}

static int derive_h2e(uint8_t *pwe,const uint8_t *ssid,unsigned n,const uint8_t *pw,
                      unsigned len,const uint8_t *addr) {
    uint8_t seed[32], wide[64], buf[64], other[65], zero[32]={0}, val[32], one=1;
    Num k,m;
    sha_mac(ssid,n,pw,len,seed);
    int ok=1;
    for(unsigned j=0;j<2;j++) {
        const char *label=j?"SAE Hash to Element u2 P2":"SAE Hash to Element u1 P1";
        unsigned l=sizeof("SAE Hash to Element u1 P1")-1;
        memcpy(buf,label,l); buf[l]=1;
        sha_mac(seed,32,buf,l+1,wide);
        memcpy(buf,wide,32); memcpy(buf+32,label,l); buf[32+l]=2;
        sha_mac(seed,32,buf,33+l,wide+32);
        ok&=map_p256(j?other:pwe,wide);
    }
    const br_ec_impl *ec=br_ec_p256_m64_get();
    ok&=ec->muladd(pwe,other,65,&one,1,&one,1,BR_EC_secp256r1);
    sha_mac(zero,32,addr,12,val);
    br_i31_decode(m,order_n,32); m[1]--;
    reduce_bytes(k,val,32,m);
    Num one_num;
    br_i31_zero(one_num,m[0]); one_num[1]=1;
    br_i31_add(k,one_num,1);
    br_i31_encode(val,32,k);
    ok&=ec->mul(pwe,65,val,32,BR_EC_secp256r1);
    erase(seed,sizeof seed); erase(wide,sizeof wide); erase(buf,sizeof buf);
    erase(other,sizeof other); erase(k,sizeof k);
    return ok;
}

/* Fixed work for legacy SAE. Select the first valid candidate without
 * branching on its position. Fail closed if all 40 candidates miss. */
static int derive_legacy(uint8_t *pwe,const uint8_t *pw,unsigned len,const uint8_t *addr) {
    uint8_t input[64],seed[32],candidate[32],point[65];
    Num p,x;
    br_i31_decode(p,prime,32);
    memcpy(input,pw,len);
    unsigned found=0;
    for(unsigned i=1;i<=40;i++) {
        input[len]=i;
        sha_mac(addr,12,input,len+1,seed);
        kdf256(seed,"SAE Hunting and Pecking",prime,32,candidate,32);
        unsigned ok=br_i31_decode_mod(x,candidate,32,p);
        ok&=curve_y(point,x,p,seed[31]);
        br_ccopy(ok&(1^found),pwe,point,65);
        found|=ok;
    }
    erase(input,sizeof input); erase(seed,sizeof seed); erase(candidate,sizeof candidate);
    erase(point,sizeof point); erase(x,sizeof x);
    return found;
}

static int valid_scalar(Num v,const uint8_t *bytes,const Num q) {
    unsigned ok=br_i31_decode_mod(v,bytes,32,q);
    return ok && !br_i31_iszero(v) && !equal(bytes,(const uint8_t[32]){[31]=1},32);
}
static int sae_prepare(Sae *s,const uint8_t *mac,const uint8_t *ap,
                       const uint8_t *ssid,unsigned n,const uint8_t *pw,unsigned len,int h2e) {
    const br_ec_impl *ec=br_ec_p256_m64_get();
    if(!ec || !len || len>63) return 0;
    uint8_t addr[12], mask[32], element[65];
    Num q,r,m;
    br_i31_decode(q,order_n,32);
    int first=memcmp(mac,ap,6)>0;
    memcpy(addr,first?mac:ap,6); memcpy(addr+6,first?ap:mac,6);
    int ok=h2e?derive_h2e(s->pwe,ssid,n,pw,len,addr):derive_legacy(s->pwe,pw,len,addr);
    if(!ok || !nonce(s->random) || !nonce(mask) || equal(mask,s->random,32) ||
       !valid_scalar(r,s->random,q) || !valid_scalar(m,mask,q)) {
        ok=0;
        goto done;
    }
    add_mod(r,m,q); br_i31_encode(s->local,32,r);
    ok=valid_scalar(r,s->local,q);
    memcpy(element,s->pwe,65);
    memcpy(r,q,sizeof r); br_i31_sub(r,m,1);
    br_i31_encode(mask,32,r);
    ok&=ec->mul(element,65,mask,32,BR_EC_secp256r1);
    memcpy(s->local+32,element+1,64);
done:
    erase(mask,sizeof mask); erase(element,sizeof element);
    erase(r,sizeof r); erase(m,sizeof m);
    if(!ok) erase(s,sizeof *s);
    return ok;
}

static int sae_peer(Sae *s,const uint8_t *peer,uint8_t *pmk) {
    const br_ec_impl *ec=br_ec_p256_m64_get();
    Num q,k,v;
    br_i31_decode(q,order_n,32);
    if(!valid_scalar(k,peer,q) || equal(s->local,peer,96) ||
       memcmp(peer+32,prime,32)>=0 || memcmp(peer+64,prime,32)>=0) return 0;
    uint8_t shared[65], element[65]={4}, one=1, seed[32], sum[32], keys[64], zero[32]={0};
    memcpy(element+1,peer+32,64);
    memcpy(shared,s->pwe,65);
    int ok=ec->muladd(shared,element,65,peer,32,&one,1,BR_EC_secp256r1);
    if(ok) ok=ec->mul(shared,65,s->random,32,BR_EC_secp256r1);
    if(ok) {
        sha_mac(zero,32,shared+1,32,seed);
        br_i31_decode_mod(v,s->local,32,q);
        add_mod(k,v,q); br_i31_encode(sum,32,k);
        kdf256(seed,"SAE KCK and PMK",sum,32,keys,64);
        memcpy(s->peer,peer,96); memcpy(s->kck,keys,32);
        memcpy(pmk,keys+32,32);
    }
    erase(shared,sizeof shared); erase(seed,sizeof seed); erase(keys,sizeof keys);
    return ok;
}
static void sae_confirm(const Sae *s,unsigned count,int tx,uint8_t *out) {
    uint8_t buf[194];
    put16(buf,count);
    memcpy(buf+2,tx?s->local:s->peer,96);
    memcpy(buf+98,tx?s->peer:s->local,96);
    sha_mac(s->kck,32,buf,sizeof buf,out);
    erase(buf,sizeof buf);
}
