#pragma once

#include <stdint.h>

// Ask the BIOS of the video card something (interrupt 0x10). Everything else on
// this processor stands still meanwhile.

struct BiosRegisters {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
    uint32_t edi;
    uint32_t ebp; // only from the BIOS, like es
    uint32_t es;
};

// The BIOS only reaches the first 1 MB. This part of it is for answers; use its
// address as edi.
#define BIOS_BUFFER 0x9000
#define BIOS_BUFFER_SIZE 512

// The buffer is copied from and to memory there, if it isn't NULL.
void bios_video(struct BiosRegisters* registers, void* buffer);
