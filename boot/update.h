/* Shared by the PE loader and the freestanding kernel. All fields LE x64.
 * Sector offsets below are relative to the ESP, never the whole disk. */
#ifndef TEZZ_UPDATE_H
#define TEZZ_UPDATE_H
#include <stdint.h>
#include <string.h>
#include "bearssl.h"
#include "native.h"
#ifdef TEZZ_UPDATE_KEY
#include "update_key.h"
#else
static unsigned char update_key[65];
#endif

enum { ESP_START=2048, ESP_SIZE=96256, SLOT_SECTORS=12288,
       RESERVED=32+2*SLOT_SECTORS, MAX_IMAGE=(SLOT_SECTORS-1)*512 };
typedef struct {
    char magic[8]; /* TZUPD001 */
    uint64_t sequence;
    uint32_t size, abi;
    char target[16], version[24];
    unsigned char digest[32], reserved[352], signature[64];
} Package;
typedef struct {
    char magic[8]; /* TZBOOT01 */
    uint64_t generation, id[2];
    uint32_t active, previous, pending, installed;
    uint64_t high, sequence[2];
    uint32_t attempted;
    uint32_t automatic;
    unsigned char pad[428];
    uint32_t crc;
} BootRecord;
typedef struct {
    uint64_t id[2], generation, slot, trial, sequence;
} BootSelection;
_Static_assert(sizeof(Package)==512 && offsetof(Package,signature)==448,"package layout");
_Static_assert(sizeof(BootRecord)==512 && offsetof(BootRecord,crc)==508,"record layout");
_Static_assert(sizeof(BootSelection)==48,"handoff");

static uint32_t record_crc(const BootRecord *s) {
    uint32_t v=~0u;
    const unsigned char *p=(const unsigned char *)s;
    for (unsigned i=0;i<508;i++) {
        v^=p[i];
        for (unsigned j=0;j<8;j++) v=(v>>1)^((0u-(v&1))&0xedb88320u);
    }
    return ~v;
}
static int valid_record(const BootRecord *s) {
    return !memcmp(s->magic,"TZBOOT01",8) && (s->id[0]|s->id[1]) &&
        s->generation && s->generation < UINT64_MAX-1 &&
        s->active<=2 && s->previous<=2 && s->pending<=2 && s->installed<=1 &&
        (!s->pending || (s->pending!=s->active && s->installed)) &&
        s->automatic<=1 && s->attempted<=1 && s->crc==record_crc(s);
}
static BootRecord *newest(BootRecord *a,BootRecord *b) {
    if (!valid_record(a)) return valid_record(b)?b:NULL;
    if (!valid_record(b)) return a;
    if (memcmp(a->id,b->id,16) || (a->generation==b->generation && memcmp(a,b,512))) return NULL;
    return b->generation>a->generation?b:a;
}
/* Bit 1 of the handoff trial field identifies a native GPT boot. */
enum { NATIVE_BOOT=2 };
static int native_record(const BootRecord *s,const NativeMap *map) {
    return s && s->installed && s->active && s->sequence[s->active-1] &&
        s->high>=s->sequence[s->active-1] && (!s->previous || s->previous!=s->active) &&
        !memcmp(s->id,map->part[4],16) && !memcmp(s->pad,"TZGPT001",8) &&
        !memcmp(s->pad+8,map->disk,16) && !memcmp(s->pad+24,map->part,80);
}
static unsigned record_sector(uint64_t gen) { return (gen&1)?16:24; }
static unsigned slot_sector(unsigned slot) { return slot==1?32:32+SLOT_SECTORS; }
static void update_hash(const void *data,size_t n,unsigned char out[32]) {
    br_sha256_context ctx;
    br_sha256_init(&ctx);
    br_sha256_update(&ctx,data,n);
    br_sha256_out(&ctx,out);
}
static int signed_header(const Package *p) {
    unsigned char digest[32];
    if (update_key[0]!=4 || memcmp(p->magic,"TZUPD001",8) ||
        memcmp(p->target,"x86_64-stable\0\0",16) || p->abi!=1 || !p->sequence ||
        p->size<64 || p->size>MAX_IMAGE || !p->version[0] || p->version[23]) return 0;
    for (unsigned i=0;i<23 && p->version[i];i++)
        if (p->version[i]!='.' && (p->version[i]<'0' || p->version[i]>'9')) return 0;
    br_ec_public_key key={BR_EC_secp256r1,update_key,65};
    update_hash(p,448,digest);
    return br_ecdsa_i31_vrfy_raw(&br_ec_prime_i31,digest,32,&key,p->signature,64);
}
static int image_matches(const Package *p,const void *image) {
    unsigned char d[32];
    update_hash(image,p->size,d);
    return !memcmp(d,p->digest,32) && !memcmp(image,"\177ELF\2\1\1",7) &&
        !memcmp((const char *)image+16,"\2\0\76\0",4);
}
#endif
