#include "power.h"
#include "port.h"

void power_reboot() {
    __asm__ volatile ("cli");

    // the keyboard controller can reset the computer
    for (int i = 0; i < 100000 && (port_read(0x64) & 2); i++) {
    }
    port_write(0x64, 0xFE);

    while (1) {
        __asm__ volatile ("hlt");
    }
}
