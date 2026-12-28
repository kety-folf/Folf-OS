#pragma once

#include "net.h"

// Ask the network for an address and save it in net_settings.
enum NetResult dhcp_get_address(const uint8_t mac[6]);
