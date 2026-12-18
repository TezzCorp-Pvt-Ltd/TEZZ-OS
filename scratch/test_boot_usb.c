/* Simulate a late A/B stick, an unrelated USB and the internal SSD. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/storage.c"

static int waits, cursor, available_at=2, mounted, busy;
static int sata_mode, writes;
static uint8_t marker[512];
static SataDisk disk={.serial="drive-1",.sectors=8192,.logical=512};

int tezz_boot_usb_expected(void) { return !sata_mode; }
int tezz_boot_usb_matches(void) { return cursor==2; }
int tezz_usb_wait_boot(void) { ++waits; return 1; }
int64_t TEZZ_ABI vfs__volume_status(void) { return mounted; }
int64_t TEZZ_ABI tezz_usb_prepare_storage(void) { return busy ? -1 : 0; }
void TEZZ_ABI tezz_usb_msc_reset(void) { cursor=0; }
int64_t TEZZ_ABI tezz_usb_msc_next(void) {
    ++cursor;
    if (cursor==1 || (cursor==2 && waits>=available_at)) return 106496;
    return 0;
}
int64_t TEZZ_ABI tezz_usb_msc_read(int64_t l,int64_t n,void *p) {
    assert(cursor==2 && l==98304 && n==1);
    memset(p,0,512);
    return 0;
}
int64_t TEZZ_ABI tezz_usb_msc_write(int64_t l,int64_t n,void *p) { abort(); }
int64_t TEZZ_ABI tezz_usb_msc_flush(void) { abort(); }
int tezz_usb_finish_redundant_write(void) { return 0; }
int64_t TEZZ_ABI tezz_ahci_next(void) {
    assert(sata_mode);
    return drive_count ? 0 : disk.sectors;
}
const SataDisk *tezz_ahci_current(void) { return &disk; }
const char *tezz_ahci_error(void) { return ""; }
int tezz_ahci_select(const SataDisk *target) { assert(sata_mode); return 0; }
int tezz_ahci_verify(const SataDisk *target) { return memcmp(target->serial,disk.serial,20); }
int64_t TEZZ_ABI tezz_ahci_read(int64_t l,int64_t n,void *p) {
    assert(sata_mode && !l && n==1);
    memcpy(p,marker,512);
    return 0;
}
int64_t TEZZ_ABI tezz_ahci_write(int64_t l,int64_t n,void *p) {
    assert(sata_mode && (l==4098 || l==8190) && n==1);
    ++writes;
    return 0;
}
int64_t TEZZ_ABI tezz_ahci_flush(void) { abort(); }

int main(void) {
    unsigned char sector[512];
    assert(tezz_blk_next()==8192 && waits==2 && cursor==2);
    assert(tezz_blk_read(0,1,sector)==0 && tezz_blk_read(8192,1,sector)<0);
    mounted=1;
    assert(tezz_update_media() && !tezz_find_home_again() && !tezz_blk_flush());
    mounted=0;
    restart_usb_search();
    boot_retries=waits=0;
    available_at=4;
    assert(!tezz_blk_next() && waits==3 && !tezz_blk_kind());
    assert(tezz_usb_make_persist()<0);
    busy=1;
    assert(!tezz_find_home_again());
    busy=0;
    available_at=3;
    assert(tezz_find_home_again() && tezz_blk_next()==8192 && cursor==2);
    mounted=1;
    assert(tezz_blk_write(0,1,sector)<0 && tezz_blk_write(4098,2,sector)<0);
    puts("PASS delayed boot USB, bounded waits, retry and isolation");

    mounted=0;
    restart_usb_search();
    sata_mode=1;
    memcpy(marker,"TZFSVOL1",8);
    put_u32_le(marker+8,1);
    put_u32_le(marker+12,2049);
    put_u32_le(marker+16,512);
    put_u32_le(marker+20,crc32_ieee(marker,20));
    assert(tezz_storage_probe()==1 && tezz_blk_next()==8192 && tezz_blk_kind()==1);
    assert(tezz_blk_write(1,1,sector)<0);
    assert(!tezz_blk_read(0,1,sector));
    mounted=1;
    assert(tezz_blk_write(0,1,sector)<0 && tezz_blk_write(4098,2,sector)<0);
    assert(tezz_blk_write(4098,1,sector)==0 && writes==1);
    memcpy(marker,"TZFSVOL2",8);
    put_u32_le(marker+8,2);
    put_u32_le(marker+12,4095);
    put_u32_le(marker+20,crc32_ieee(marker,20));
    assert(!tezz_blk_read(0,1,sector));
    assert(tezz_blk_write(0,1,sector)<0 && tezz_blk_write(8190,2,sector)<0);
    assert(!tezz_blk_write(8190,1,sector) && writes==2);
    disk.serial[6]='2';
    assert(tezz_blk_write(1,1,sector)<0 && writes==2);
    disk.serial[6]='1';
    assert(tezz_blk_write(1,1,sector)<0 && writes==2);
    puts("PASS mount, marker and tail guards, changed identity blocks further writes");
}
