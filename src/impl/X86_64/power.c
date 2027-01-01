#include "power.h"
#include "acpi.h"
#include "port.h"

#define CONTROL_IS_ACPI (1 << 0) // otherwise the BIOS still controls the power
#define CONTROL_KIND_SHIFT 10
#define CONTROL_KIND (7 << CONTROL_KIND_SHIFT)
#define CONTROL_GO (1 << 13)
#define SECOND 1000000 // reading a port takes about 1 microsecond

static uint16_t make_control(uint16_t old, uint8_t value) {
    return (old & ~(CONTROL_KIND | CONTROL_GO)) | (value << CONTROL_KIND_SHIFT & CONTROL_KIND) | CONTROL_GO;
}

void power_off() {
    struct AcpiPowerOff off;

    if (!acpi_find_power_off(&off)) {
        return;
    }

    // ask the BIOS to let us do it
    if (off.enable_port != 0 && off.enable_value != 0 && !(port_read_word(off.ports[0]) & CONTROL_IS_ACPI)) {
        port_write(off.enable_port, off.enable_value);
        for (int i = 0; i < 3 * SECOND && !(port_read_word(off.ports[0]) & CONTROL_IS_ACPI); i++) {
        }
    }

    // the last write switches it off
    if (off.ports[1] != 0) {
        uint16_t second = make_control(port_read_word(off.ports[1]), off.values[1]);
        port_write_word(off.ports[0], make_control(port_read_word(off.ports[0]), off.values[0]));
        port_write_word(off.ports[1], second);
    } else {
        port_write_word(off.ports[0], make_control(port_read_word(off.ports[0]), off.values[0]));
    }
    for (int i = 0; i < 2 * SECOND; i++) {
        port_read(0x64);
    }
}

void power_reboot() {
    __asm__ volatile ("cli");

    // the keyboard controller can reset the computer
    for (int i = 0; i < 100000 && (port_read(0x64) & 2); i++) {
    }
    port_write(0x64, 0xFE);

    // and on newer ones without it, the chipset
    for (int i = 0; i < SECOND / 2; i++) {
        port_read(0x64);
    }
    port_write(0xCF9, 0x02);
    port_write(0xCF9, 0x06);

    while (1) {
        __asm__ volatile ("hlt");
    }
}
