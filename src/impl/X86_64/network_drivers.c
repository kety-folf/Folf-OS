#include "network_drivers.h"
#include "net.h"
#include "network_cards.h"

#include <stddef.h>

static struct NetworkCard* (*const drivers[])(const struct PciDevice* device) = { intel_start, realtek_start };

void network_drivers_start() {
    struct PciDevice device;
    uint32_t position = 0;

    while (network_cards_count() < MOST_NETWORK_CARDS && pci_next(&position, &device)) {
        for (size_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
            struct NetworkCard* card = drivers[i](&device);

            if (card != NULL) {
                net_add_card(card);
                break;
            }
        }
    }
}
