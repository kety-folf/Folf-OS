#include "swap_text.h"

const char* swap_problem(enum SwapProblem problem) {
    switch (problem) {
        case SWAP_FINE: return "fine";
        case SWAP_IS_PORTABLE: return "this needs an installed Folf-OS";
        case SWAP_BAD_DRIVE: return "this drive can't have a swap file";
        case SWAP_NO_SPACE: return "there isn't enough space on the drive";
        case SWAP_NO_MEMORY: return "not enough memory";
        case SWAP_STILL_NEEDED: return "programs still need it, so close some first";
        case SWAP_BAD_SIZE: return "the size must be 64M or more, like 512M or 2G";
        case SWAP_DISK_ERROR: return "the disk reports an error";
        case SWAP_STOPPED: return "stopped";
        case SWAP_IS_CHANGING: return "it is being changed already";
        case SWAP_ONLY_ADMINS: return "only an admin can change it";
    }
    return "unknown problem";
}

uint64_t swap_read_size(const char* text) {
    uint64_t number = 0;

    for (; *text >= '0' && *text <= '9' && number < 1000000; text++) {
        number = number * 10 + (*text - '0');
    }
    int shift = *text == 'M' || *text == 'm' ? 20 : *text == 'G' || *text == 'g' ? 30 : 0;
    return shift != 0 && text[1] == '\0' ? number << shift : 0;
}
