/* Read-only, explicit import from one additional USB disk. 512-byte
 * sectors, FAT16/32, root directory, short names, no replacement. */
#include <stdint.h>
#define ABI __attribute__((ms_abi))
extern int64_t tezz_extra_drive(int *);
extern int tezz_extra_read(int,uint32_t,void *);
extern int64_t ABI vfs__vfs_resolve_path(const char *);
extern int64_t ABI vfs__node_type(int64_t);
extern int64_t ABI vfs__vfs_mkdir(const char *);
extern int64_t ABI vfs__write_bytes(const char *,const char *,int64_t);
extern int64_t ABI vfs__vfs_remove(const char *);
typedef uint8_t Byte;
typedef uint32_t U32;
typedef struct {
    int index;
    U32 start, sectors, fat, root, root_blocks, data, cluster_size, clusters, width;
    unsigned budget;
} Volume;
static U32 le16(const Byte *p){return p[0]|((U32)p[1]<<8);}
static U32 le32(const Byte *p){return le16(p)|(le16(p+2)<<16);}
static int read_block(Volume *v,U32 lba,Byte *p){
    if(lba>=v->sectors || !v->budget) return 0;
    v->budget--;
    return !tezz_extra_read(v->index,v->start+lba,p);
}
static int boot_record(Volume *v,const Byte *b){
    U32 sz=b[13],reserved=le16(b+14),copies=b[16],roots=le16(b+17);
    U32 blocks=le16(b+19),fat=le16(b+22);
    if(!blocks) blocks=le32(b+32);
    if(!fat) fat=le32(b+36);
    if(le16(b+510)!=0xaa55 || le16(b+11)!=512 || !sz || (sz&(sz-1)) ||
       !reserved || !copies || copies>2 || !fat || blocks>v->sectors) return 0;
    uint64_t root=reserved+(uint64_t)copies*fat;
    uint64_t data=root+(roots+15)/16;
    if(data>=blocks) return 0;
    U32 clusters=(blocks-data)/sz;
    if(clusters<4085 || clusters>=0x0ffffff0-2) return 0;
    U32 width=clusters<65525?2:4;
    if((uint64_t)fat*512<(uint64_t)(clusters+2)*width) return 0;
    if(width==2 && (!roots || !le16(b+22) || roots%16)) return 0;
    if(width==4 && (roots || le16(b+22) || (le16(b+40)&128))) return 0;
    v->sectors=blocks; v->fat=reserved; v->root_blocks=roots/16;
    v->root=width==2?(U32)root:le32(b+44);
    v->data=data; v->cluster_size=sz; v->clusters=clusters; v->width=width;
    return 1;
}
static int mount(Volume *v){
    Byte b[512];
    if(!read_block(v,0,b) || le16(b+510)!=0xaa55) return 0;
    if(boot_record(v,b)) return 1;
    for(unsigned i=446;i<510;i+=16){
        U32 type=b[i+4],start=le32(b+i+8),len=le32(b+i+12);
        if(type!=4 && type!=6 && type!=11 && type!=12 && type!=14) continue;
        if(!start || start>=v->sectors || !len || len>v->sectors-start) return 0;
        v->start=start; v->sectors=len;
        return read_block(v,0,b) && boot_record(v,b);
    }
    return 0;
}
static int valid(const Volume *v,U32 c){
    return c>=2 && c-2<v->clusters && c<(v->width==2?0xfff0:0xffffff0);
}
static U32 next(Volume *v,U32 c){
    Byte b[512];
    U32 off=c*v->width;
    if(!read_block(v,v->fat+off/512,b)) return 1;
    U32 n=v->width==2?le16(b+off%512):le32(b+off%512)&0xfffffff;
    return n>=(v->width==2?0xfff8:0xffffff8)?0:n;
}
static int file(Volume *v,const Byte *d,U32 bytes){
    static Byte content[65536];
    char path[32]="/home/USB/";
    unsigned pos=10;
    if(bytes>sizeof content) return 0;
    for(unsigned i=0;i<11;i++){
        Byte c=d[i];
        if(c==' ') continue;
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') ||
             (c>='0' && c<='9') || c=='_' || c=='-' || c=='~')) return 0;
        if(i==8) path[pos++]='.';
        path[pos++]=c;
    }
    if(pos==10 || vfs__vfs_resolve_path(path)>=0) return 0;
    U32 c=le16(d+26),used=0;
    if(v->width==4) c|=(le16(d+20)&0xfffU)<<16;
    while(used<bytes){
        if(!valid(v,c)) return -1;
        for(U32 j=0;j<v->cluster_size && used<bytes;j++,used+=512)
            if(!read_block(v,v->data+(c-2)*v->cluster_size+j,content+used)) return -1;
        c=next(v,c);
    }
    if(c) return -1;
    if(vfs__write_bytes(path,(const char *)content,bytes)!=bytes){
        vfs__vfs_remove(path);
        return -1;
    }
    return 1;
}
int64_t ABI tezz_usb_import(void){
    Volume v={0};
    int64_t size=tezz_extra_drive(&v.index);
    if(size<=0 || size>0xffffffff) return -1;
    v.sectors=size; v.budget=640;
    if(!mount(&v)) return -2;
    int64_t dir=vfs__vfs_resolve_path("/home/USB");
    if(dir<0) dir=vfs__vfs_mkdir("/home/USB");
    if(dir<=0 || vfs__node_type(dir)!=2) return -3;
    unsigned count=0,blocks=0,total=0;
    U32 c=v.root;
    do {
        if(v.width==4 && !valid(&v,c)) return -4;
        U32 base=v.width==2?c:v.data+(c-2)*v.cluster_size;
        for(U32 j=0;j<(v.width==2?v.root_blocks:v.cluster_size);j++){
            Byte b[512];
            if(++blocks>64 || !read_block(&v,base+j,b)) return -4;
            for(unsigned i=0;i<512;i+=32){
                if(!b[i]) return count;
                if(b[i]==229 || (b[i+11]&0x1e)) continue;
                U32 bytes=le32(b+i+28);
                if(bytes>131072-total) continue;
                int copied=file(&v,b+i,bytes);
                if(copied<0) return -4;
                if(copied){total+=bytes; if(++count>=16) return count;}
            }
        }
        c=v.width==2?0:next(&v,c);
    } while(c);
    return count;
}
