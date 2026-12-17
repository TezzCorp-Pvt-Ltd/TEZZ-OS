/* Read-only USB MTP initiator. Import only from a user-created TEZZOS
 * folder on primary storage. No device writes, recursion or background IO. */
#include <stdint.h>
#include <stddef.h>
extern void *memcpy(void *,const void *,size_t);
extern int memcmp(const void *,const void *,size_t);
#define ABI __attribute__((ms_abi))
typedef uint8_t Byte;
typedef uint32_t U32;
extern int tezz_mtp_open(void);
extern int tezz_mtp_bulk(int, int, Byte *, unsigned);
extern void tezz_mtp_abort(int);
extern int64_t ABI pit__uptime_ms(void);
extern int64_t ABI vfs__vfs_resolve_path(const char *);
extern int64_t ABI vfs__node_type(int64_t);
extern int64_t ABI vfs__vfs_mkdir(const char *);
extern int64_t ABI vfs__write_bytes(const char *,const char *,int64_t);
extern int64_t ABI vfs__vfs_remove(const char *);

enum { OPEN=0x1002, CLOSE=0x1003, STORAGE=0x1004, HANDLES=0x1007,
       INFO=0x1008, OBJECT=0x1009, OK=0x2001, DIRECTORY=0x3001 };
typedef struct { int index; U32 id; int64_t deadline; unsigned budget; } Session;
static Byte payload[65536], packet[2048];
static U32 le16(const Byte *p){ return p[0]|((U32)p[1]<<8); }
static U32 le32(const Byte *p){ return le16(p)|(le16(p+2)<<16); }
static void put(Byte *p,U32 value){
    for(int i=0;i<4;i++) p[i]=(Byte)(value>>(i*8));
}
static int receive(Session *s){
    if(!s->budget || pit__uptime_ms()>=s->deadline) return -1;
    --s->budget;
    return tezz_mtp_bulk(s->index,1,packet,sizeof packet);
}
static int header(Session *s,U32 id){
    int n=receive(s);
    if(n==0) n=receive(s); /* optional zero packet at a bulk boundary */
    if(n<12 || le32(packet+8)!=id) return -1;
    return n;
}
/* Nonnegative payload length, -1 for lost framing, -2 for a device error. */
static int request(Session *s,U32 op,U32 arg,U32 parent){
    U32 id=s->id++, size=op==HANDLES?24:(op==CLOSE || op==STORAGE?12:16);
    put(packet,size); put(packet+4,1|(op<<16)); put(packet+8,id);
    put(packet+12,arg); put(packet+16,0); put(packet+20,parent);
    if(pit__uptime_ms()>=s->deadline || tezz_mtp_bulk(s->index,0,packet,size)!=(int)size) return -1;
    int n=header(s,id);
    if(n<0) return -1;
    int data=le16(packet+4)==2;
    U32 bytes=0;
    if(data){
        U32 total=le32(packet);
        if(total<(U32)n || total>sizeof payload+12 || le16(packet+6)!=op) return -1;
        bytes=total-12;
        U32 used=n-12;
        memcpy(payload,packet+12,used);
        while(used<bytes){
            n=receive(s);
            if(n<=0 || (U32)n>bytes-used) return -1;
            memcpy(payload+used,packet,n);
            used+=n;
        }
        n=header(s,id);
    }
    if(n<12 || n>32 || n%4 || le32(packet)!=(U32)n || le16(packet+4)!=3) return -1;
    if(le16(packet+6)!=OK) return -2;
    if(data!=(op!=OPEN && op!=CLOSE)) return -1;
    return (int)bytes;
}

static int handles(Session *s,U32 storage,U32 parent,U32 *out,unsigned cap){
    int n=request(s,HANDLES,storage,parent);
    if(n<0) return n;
    if(n<4 || n%4 || le32(payload)!=(U32)(n/4-1)) return -2;
    unsigned count=le32(payload);
    if(count>cap) count=cap;
    for(unsigned i=0;i<count;i++) out[i]=le32(payload+4+4*i);
    return (int)count;
}

/* ObjectInfo has a 52-byte fixed prefix followed by a counted UTF-16 name. */
static int object_name(int n,char *dest){
    if(n<53) return 0;
    unsigned count=payload[52];
    if(count<2 || count>32 || 53+2*count>(unsigned)n || le16(payload+51+2*count)!=0) return 0;
    for(unsigned i=0;i<count-1;i++){
        U32 c=le16(payload+53+2*i);
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
             c=='-' || c=='_' || (i && (c=='.' || c==' ')))) return 0;
        dest[i]=(char)c;
    }
    dest[count-1]=0;
    return 1;
}

static int import_folder(Session *s){
    int n=request(s,STORAGE,0,0);
    if(n<0) return n;
    if(n<8 || n%4 || le32(payload)!=(U32)(n/4-1)) return -2;
    U32 storage=le32(payload+4), ids[96], folder=0;
    if(!storage || storage==UINT32_MAX) return -2;
    int count=handles(s,storage,UINT32_MAX,ids,96);
    if(count<0) return count;
    for(int i=0;i<count;i++){
        char name[32]={0};
        n=request(s,INFO,ids[i],0);
        if(n==-1) return -1;
        if(object_name(n,name) && le32(payload)==storage && le16(payload+4)==DIRECTORY &&
           !memcmp(name,"TEZZOS",7)){ folder=ids[i]; break; }
    }
    if(!folder || folder==UINT32_MAX) return -3;
    count=handles(s,storage,folder,ids,96);
    if(count<0) return count;
    int64_t dir=vfs__vfs_resolve_path("/home/Phone");
    if(dir<0) dir=vfs__vfs_mkdir("/home/Phone");
    if(dir<=0 || vfs__node_type(dir)!=2) return -4;
    int copied=0;
    U32 remaining=131072;
    for(int i=0;i<count && copied<16;i++){
        char path[sizeof("/home/Phone/")+31]="/home/Phone/";
        n=request(s,INFO,ids[i],0);
        if(n==-1) return -1;
        if(!object_name(n,path+sizeof("/home/Phone/")-1) || le32(payload)!=storage ||
           le32(payload+38)!=folder || le16(payload+4)==DIRECTORY ||
           le16(payload+6)!=0 || vfs__vfs_resolve_path(path)>=0) continue;
        U32 size=le32(payload+8);
        if(size>sizeof payload || size>remaining) continue;
        n=request(s,OBJECT,ids[i],0);
        if(n==-1) return -1;
        if(n!=(int)size) return -2;
        if(vfs__write_bytes(path,(const char *)payload,size)!=size){
            vfs__vfs_remove(path);
            return -4;
        }
        remaining-=size;
        ++copied;
    }
    return copied;
}
int64_t ABI tezz_phone_import(void){
    Session s={tezz_mtp_open(),0,pit__uptime_ms()+5000,640};
    if(s.index<0) return -1;
    int result=request(&s,OPEN,1,0);
    if(result==0){
        result=import_folder(&s);
        if(result!=-1 && request(&s,CLOSE,0,0)!=0) result=-1;
    }
    if(result==-1){ tezz_mtp_abort(s.index); return -5; }
    return result;
}
