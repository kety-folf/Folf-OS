#pragma once

#include "picture.h"
#include "window.h"

// What is behind the windows, and the file that remembers it: settings.txt, in
// the folder of each person.

enum PictureSize {
    SIZE_FILL, // no edges, but some of the picture may be cut off
    SIZE_FIT, // all of the picture
    SIZE_CENTER, // not bigger or smaller
    NUM_SIZES,
};

struct Background {
    uint32_t color;
    char picture[PATH_SIZE]; // or empty
    enum PictureSize size;
};

void background_load(struct Background* background); // the normal one if there is no file
bool background_save(const struct Background* background);

// Read its picture into memory from room.h. Returns what is wrong, or NULL.
const char* background_read_picture(const struct Background* background, struct Picture* picture);

// Draw it in memory from room.h, as big as the desktop. Picture is NULL for only
// a color. Returns NULL if there is no memory.
uint32_t* background_draw(const struct Background* background, const struct Picture* picture, int width, int height);

// All of the above: what "settings apply" does when the desktop starts
bool background_apply_saved();

bool read_color(const char* text, uint32_t* color); // like 1F6F78
