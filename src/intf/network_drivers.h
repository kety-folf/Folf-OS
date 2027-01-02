#pragma once

#include "network_card.h"
#include "pci.h"

// Find and start all network cards that are built in. The ones with USB are in usb_network.c.
void network_drivers_start();

// Each of these starts a card if it knows it, and otherwise returns NULL.
struct NetworkCard* intel_start(const struct PciDevice* device);
struct NetworkCard* realtek_start(const struct PciDevice* device);
