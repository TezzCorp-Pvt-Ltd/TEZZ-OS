/* USB mass-storage policy. A failed transport has unknown completion.
 * Only a complete command-failed CSW permits a subsequent REQUEST SENSE. */
#ifndef TEZZ_MSC_SYNC_H
#define TEZZ_MSC_SYNC_H
#include <stdint.h>
enum { MSC_REJECTED = -2, MSC_NO_BARRIER = -3 };

/* Match the removable General UDisk rev 5.00 measured on the Dell.
 * The VID/PID is reused by unrelated USB bridges. */
static int general_udisk(uint32_t id, const uint8_t *inq, unsigned n) {
    static const char name[]="General UDisk           5.00";
    if (id!=0xabcd1234 || n!=36 || inq[0]!=0 || inq[1]!=128 || inq[4]!=31) return 0;
    for (unsigned i=0;i<28;i++) if (inq[8+i]!=(uint8_t)name[i]) return 0;
    return 1;
}

/* This controller returns a mode header and one block descriptor, even
 * for a specific cache page. Do not interpret missing WCE as cache off. */
static int descriptor_only(const uint8_t *p, int n) {
    return n>=12 && p[0]==11 && !p[1] && !p[2] && p[3]==8;
}

static int sense_code(const uint8_t *data, unsigned n) {
    if (n>=14 && (data[0]&127)==0x70 && data[7]>=6)
        return ((data[2]&15)<<16) | (data[12]<<8) | data[13];
    if (n>=8 && (data[0]&127)==0x72)
        return ((data[1]&15)<<16) | (data[2]<<8) | data[3];
    return -1;
}

/* Only current, complete mode data is evidence of cache state. Accept
 * either header, optional block descriptors, and a list of mode pages. */
enum { CACHE_UNKNOWN, CACHE_OFF, CACHE_ON, CACHE_PROTECTED };
static int cache_state(const uint8_t *p, unsigned n, int ten) {
    unsigned head=ten ? 8 : 4;
    if (n<head) return CACHE_UNKNOWN;
    unsigned size=ten ? 2u+256u*p[0]+p[1] : 1u+p[0];
    unsigned descriptors=ten ? 256u*p[6]+p[7] : p[3];
    unsigned pos=head+descriptors;
    if (size<pos || size>n || descriptors%(ten && (p[4]&1) ? 16 : 8)) return CACHE_UNKNOWN;
    if (p[ten ? 3 : 2]&128) return CACHE_PROTECTED;
    int state=CACHE_UNKNOWN;
    while (pos<size) {
        if (size-pos<2) return CACHE_UNKNOWN;
        unsigned page=p[pos]&127, bytes=2u+p[pos+1];
        if (page&64) {
            if (size-pos<4) return CACHE_UNKNOWN;
            bytes=4u+256u*p[pos+2]+p[pos+3];
        }
        if (bytes>size-pos) return CACHE_UNKNOWN;
        if (page==8) {
            if (bytes<12 || state!=CACHE_UNKNOWN) return CACHE_UNKNOWN;
            state=(p[pos+2]&4) ? CACHE_ON : CACHE_OFF;
        }
        pos+=bytes;
    }
    return state;
}

static const char *msc_error(int sense) {
    if (sense<0) return "USB sense unavailable";
    switch (sense>>16) {
        case 2: return "USB device not ready";
        case 3: return "USB media error";
        case 4: return "USB hardware error";
        case 5: return "USB command unsupported";
        case 6: return "USB device state changed";
        case 7: return "USB write protected";
        case 11: return "USB command aborted";
        default: return "USB command rejected";
    }
}

/* run returns the actual response length, MSC_REJECTED with current
 * sense, or a transport failure. Never send a second command after
 * uncertain completion. All retries below are non-writing commands. */
typedef int (*MscRun)(void *, const uint8_t *, unsigned, unsigned, int *);
typedef struct {
    uint32_t first, last;
    unsigned dirty, attempts, opcode;
    int initial, sense;
    const char *result;
} MscSync;

static void msc_written(MscSync *s, uint32_t lba, unsigned count) {
    uint32_t end=lba+count-1;
    if (!s->dirty || lba<s->first) s->first=lba;
    if (!s->dirty || end>s->last) s->last=end;
    s->dirty=1;
}

static int sync_try(MscSync *s, MscRun run, void *dev, const uint8_t *cmd,
                    unsigned length, unsigned capacity) {
    ++s->attempts;
    s->opcode=cmd[0];
    s->sense=-1;
    int n=run(dev,cmd,length,capacity,&s->sense);
    if (s->attempts==1) s->initial=s->sense;
    if (n>=0 && (unsigned)n<=capacity) return n;
    if (n!=MSC_REJECTED) {
        s->sense=-1;
        s->result="USB flush transport error";
        return -1;
    }
    /* Invalid opcode, invalid CDB field or NO SENSE. None proves
     * durability, but each allows another way to establish it. */
    if (s->sense==0x052000 || s->sense==0x052400 || s->sense==0x050000 || s->sense==0)
        return MSC_REJECTED;
    s->result=msc_error(s->sense);
    return -1;
}

static int msc_sync(MscSync *s, MscRun run, void *dev, const uint8_t *reply) {
    uint8_t cmd[10]={0x35};
    s->attempts=0;
    int rc=sync_try(s,run,dev,cmd,10,0);
    /* A completed CSW with current ABORTED COMMAND can be transient.
     * Retry this idempotent barrier once. Never replay a data write,
     * treat an abort as unsupported, or retry an uncertain transport. */
    if (rc==-1 && s->initial>=0 && (s->initial>>16)==11) {
        rc=sync_try(s,run,dev,cmd,10,0);
        if (rc!=0) {
            if (rc==MSC_REJECTED) s->result=msc_error(s->sense);
            return -1;
        }
    }
    if (rc==-1) return -1;
    if (rc==0) {
        s->result="SYNCHRONIZE CACHE(10)";
        s->dirty=0;
        return 0;
    }
    int unsupported=s->initial==0x052400;
    /* Some bridges reject the special whole-device zero count. One
     * explicit range must cover every successful write since the last
     * barrier, including non-contiguous TEZZFS extents. */
    if (s->initial!=0x052000 && s->dirty && s->last-s->first<65535) {
        unsigned count=s->last-s->first+1;
        for (unsigned i=0;i<4;i++) cmd[5-i]=(uint8_t)(s->first>>(8*i));
        cmd[7]=(uint8_t)(count>>8);
        cmd[8]=(uint8_t)count;
        rc=sync_try(s,run,dev,cmd,10,0);
        if (rc==-1) return -1;
        unsupported &= s->sense==0x052400 || s->sense==0x052000;
        if (rc==0) {
            s->result="SYNCHRONIZE CACHE(10) range";
            s->dirty=0;
            return 0;
        }
    }
    uint8_t wide[16]={0x91};
    rc=sync_try(s,run,dev,wide,16,0);
    if (rc==-1) return -1;
    if (rc==0) {
        s->result="SYNCHRONIZE CACHE(16)";
        s->dirty=0;
        return 0;
    }
    unsupported &= s->sense==0x052400 || s->sense==0x052000;
    unsigned empty_pages=0;
    /* Try current caching parameters with and without DBD, then all
     * current pages for devices that do not implement page selection. */
    static const uint8_t modes[][3]={
        {6,8,8},{6,0,8},{10,8,8},{10,0,8},{6,0,63},{10,0,63}
    };
    for (unsigned i=0;i<sizeof modes/sizeof modes[0];++i) {
        unsigned length=modes[i][0];
        int ten=length==10;
        uint8_t mode[10]={ten ? 0x5a : 0x1a,modes[i][1],modes[i][2]};
        mode[length-2]=mode[2]==63 ? 252 : 64;
        rc=sync_try(s,run,dev,mode,length,mode[length-2]);
        if (rc==-1) return -1;
        if (rc==MSC_REJECTED) {
            unsupported &= s->sense==0x052400 || s->sense==0x052000;
            continue;
        }
        if (!ten && descriptor_only(reply,rc)) {
            if (!mode[1]) empty_pages |= mode[2]==8 ? 1u : 2u;
        } else if (ten || !mode[1] || rc<4 || reply[0]!=3 || reply[1] || reply[2] || reply[3]) {
            unsupported=0;
        }
        int state=cache_state(reply,(unsigned)rc,ten);
        if (state==CACHE_OFF) {
            s->result=ten ? "MODE SENSE(10) cache off" : "MODE SENSE(6) cache off";
            s->dirty=0;
            return 0;
        }
        if (state==CACHE_ON || state==CACHE_PROTECTED) {
            s->result=state==CACHE_ON ? "USB cache on, flush failed" : "USB write protected";
            return -1;
        }
    }
    s->result="USB cache status unknown";
    /* Still a failure for every caller requiring a real barrier. */
    return unsupported && empty_pages==3 ? MSC_NO_BARRIER : -1;
}
#endif
