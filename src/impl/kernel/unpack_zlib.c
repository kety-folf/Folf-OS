#include "unpack.h"

// Programs unpack pictures with the same code.
#include "../../../programs/lib/inflate.c"

bool unpack_zlib(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done) {
    return inflate_part(data, size, to, to_size, done);
}
