#ifndef TEZZ_USB_ETHER_H
#define TEZZ_USB_ETHER_H

#include <stdint.h>

/* Called only from the foreground xHCI poller. Remove before retiring an
 * xHCI slot so neither the NIC poller nor the UI retains its DMA addresses. */
typedef struct {
    uint8_t mac[6];
    uint16_t vendor, product;
    int (*send)(const uint8_t *, unsigned);
    int (*recv)(uint8_t *, unsigned);
    int ncm;
} TezzUsbEther;

void tezz_nic_tether(const TezzUsbEther *adapter);

#endif
