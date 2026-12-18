#ifndef TEZZ_AHCI_H
#define TEZZ_AHCI_H
#include <stdint.h>

typedef struct {
    char model[41], serial[21];
    uint64_t sectors;
    uint32_t controller, port, logical, rotation;
    volatile uint32_t *registers;
} SataDisk;

const SataDisk *tezz_ahci_current(void);
int tezz_ahci_reselect(const SataDisk *target);
int tezz_ahci_select(const SataDisk *target);
int tezz_ahci_verify(const SataDisk *target);
const char *tezz_ahci_error(void);
#endif
