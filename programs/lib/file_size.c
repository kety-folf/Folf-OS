#include "files.h"

// Not in files.c, because then programs that were made earlier would change too.
int64_t file_size(const char* path) {
    return system_call(62, (uint64_t) path, 0, 0);
}
