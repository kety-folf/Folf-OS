#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FRAME_SIZE 1514 // the biggest Ethernet packet, without its checksum
#define RECEIVE_SIZE 2048

// What each driver offers. It can have more behind this.
struct NetworkCard {
    const char* name;
    uint8_t mac[6];

    bool (*has_link)(struct NetworkCard* card); // is the cable connected?
    bool (*send)(struct NetworkCard* card, const uint8_t* data, uint32_t length);

    // Get a waiting packet. Returns its length, or 0 if there isn't one.
    uint32_t (*receive)(struct NetworkCard* card, uint8_t data[RECEIVE_SIZE]);
};
