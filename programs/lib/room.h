#pragma once

#include "folf.h"

// Memory that is used again and again, for big things like pictures. Programs
// can't give memory back one piece at a time, so this forgets all of it at once.

void* room_take(size_t size); // NULL if there is no more. Not cleared.
size_t room_used();
void room_reset(size_t used); // what was taken since then is gone. 0 for all.

// Read a whole file into it. Returns what is wrong, or NULL if it worked.
const char* room_read_file(const char* path, uint8_t** data, size_t* size);
