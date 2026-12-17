/* Mock phone and VFS for the production USB MTP reader. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/mtp.c"

static unsigned op, transaction, arg, parent, phase, writes, aborts, scenario, closes;
static Byte record[4096];
int64_t ABI pit__uptime_ms(void){ return 1; }
int tezz_mtp_open(void){ return 3; }
void tezz_mtp_abort(int index){ assert(index==3); aborts++; }
int64_t ABI vfs__vfs_resolve_path(const char *s){
    if(!strcmp(s,"/home/Phone")) return 4;
    assert(!strcmp(s,"/home/Phone/test.bin"));
    return scenario==1?5:-1;
}
int64_t ABI vfs__node_type(int64_t i){ return 2; }
int64_t ABI vfs__vfs_mkdir(const char *s){ assert(0); return -1; }
int64_t ABI vfs__vfs_remove(const char *s){ assert(0); return -1; }
int64_t ABI vfs__write_bytes(const char *path,const char *data,int64_t size){
    assert(!strcmp(path,"/home/Phone/test.bin") && size==2100);
    for(unsigned i=0;i<2100;i++) assert((Byte)data[i]==(Byte)i);
    ++writes;
    return size;
}
static unsigned prepare(void){
    memset(record,0,sizeof record);
    if(op==STORAGE || op==HANDLES){
        put(record,1);
        put(record+4,op==STORAGE?22:(parent==UINT32_MAX?44:55));
        if(op==HANDLES) assert(arg==22 && (parent==44 || parent==UINT32_MAX));
        return 8;
    }
    if(op==INFO){
        assert(arg==44 || arg==55);
        put(record,22);
        put(record+4,arg==44?DIRECTORY:0x3000);
        put(record+8,2100);
        put(record+38,arg==44?0:44);
        const char *name=arg==44?"TEZZOS":(scenario==2?"../bad":"test.bin");
        record[52]=strlen(name)+1;
        for(int i=0;name[i];i++) record[53+2*i]=name[i];
        return 53+record[52]*2+3;
    }
    assert(op==OBJECT && arg==55);
    for(unsigned i=0;i<2100;i++) record[i]=i;
    return 2100;
}
int tezz_mtp_bulk(int index,int input,Byte *buf,unsigned length){
    assert(index==3);
    if(!input){
        assert(le32(buf)==length && le16(buf+4)==1);
        op=le16(buf+6);
        transaction=le32(buf+8);
        arg=length>=16?le32(buf+12):0;
        parent=length>=24?le32(buf+20):0;
        if(op==OPEN) assert(transaction==0 && arg==1);
        if(op==CLOSE) closes++;
        phase=(op==OPEN || op==CLOSE)?3:0;
        return length;
    }
    assert(length==2048);
    put(buf+8,transaction);
    if(phase==0){
        unsigned n=prepare();
        put(buf,n+12);
        put(buf+4,2|(op<<16));
        if(op==OBJECT){
            if(scenario==3) put(buf+8,transaction+1);
            phase=1;
            return 12;
        }
        memcpy(buf+12,record,n);
        phase=3;
        return n+12;
    }
    if(phase==1){
        if(scenario==4) return -1;
        memcpy(buf,record,2048);
        phase=2;
        return 2048;
    }
    if(phase==2){
        memcpy(buf,record+2048,52);
        phase=3;
        return 52;
    }
    assert(phase==3);
    phase=4;
    put(buf,12);
    put(buf+4,3|((scenario==5 && op==OBJECT?0x200f:OK)<<16));
    return 12;
}
int main(void){
    int expected[]={1,0,0,-5,-5,-2};
    for(scenario=0;scenario<6;scenario++){
        writes=aborts=closes=0;
        assert(tezz_phone_import()==expected[scenario]);
        assert(writes==(scenario==0));
        assert(aborts==(expected[scenario]==-5) && closes+aborts==1);
    }
    puts("MTP binary import, duplicate, unsafe name, transaction mismatch, timeout and refusal passed");
}
