/* Kernel ABI bridge only. TezzNative bare_net owns the protocol state. */
#include <stdint.h>
#define ABI __attribute__((ms_abi))
extern const char *tezz_nic_name(void);
extern int64_t tezz_nic_tx_frames(void);
extern uint16_t tezz_nic_vid(void), tezz_nic_did(void);
extern int64_t ABI serial__log(const char *,const char *);
extern int64_t ABI wireless__wifi_is_present(void), ABI wireless__wifi_pci_id(void);
extern const char *ABI wireless__wifi_get_hardware(void);
static int64_t snapshot[9]; /* 7 is reserved for PCI ID. 8 holds the USB request deadline in ms. */

int64_t *tezz_network_snapshot(void) { return snapshot; }
void tezz_network_log(const char *text) { serial__log("Ethernet", text); }

int64_t ABI tezz_net_info(int64_t field) {
    if (field == 6) return tezz_nic_tx_frames();
    if (field == 7) return ((int64_t)tezz_nic_vid() << 16) | tezz_nic_did();
    return field >= 0 && field < 9 ? snapshot[field] : -1;
}
const char *ABI tezz_net_adapter_name(void) { return tezz_nic_name(); }
int64_t ABI tezz_wifi_info(int64_t field) {
    if (!field) return wireless__wifi_is_present();
    return wireless__wifi_pci_id();
}
const char *ABI tezz_wifi_name(void) { return wireless__wifi_get_hardware(); }
