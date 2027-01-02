#include "background.h"
#include "room.h"
#include "settings_file.h"

#define NORMAL_COLOR 0x1F6F78 // also in src/impl/kernel/background.c

static const char* const size_names[NUM_SIZES] = { "fill", "fit", "center" };

bool read_color(const char* text, uint32_t* color) {
    uint32_t value = 0;
    int length = 0;

    for (; text[length] != '\0'; length++) {
        char digit = text[length];
        int number = digit >= '0' && digit <= '9' ? digit - '0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10
            : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10 : -1;

        if (number < 0 || length == 6) {
            return false;
        }
        value = value << 4 | number;
    }
    if (length == 6) {
        *color = value;
    }
    return length == 6;
}

// ---- The file ----

// A disk can get another name later. So for files on the same drive as the
// settings, leave the name out. Returns where the rest starts.
static const char* without_drive(const char* path, const char* settings_path) {
    size_t length = 0;

    while (path[length] != '\0' && path[length] == settings_path[length]) {
        if (path[length++] == ':') {
            return path + length;
        }
    }
    return path;
}

// The path starts with / if the drive was left out.
static void add_drive(char picture[PATH_SIZE], const char* settings_path) {
    size_t drive = 0;

    while (settings_path[drive] != ':') {
        drive++;
    }
    drive++;
    if (picture[0] == '/' && strlen(picture) + drive < PATH_SIZE) {
        memmove(picture + drive, picture, strlen(picture) + 1);
        memcpy(picture, settings_path, drive);
    }
}

void background_load(struct Background* background) {
    struct SettingsFile file;
    char value[PATH_SIZE];

    memset(background, 0, sizeof(*background));
    background->color = NORMAL_COLOR;
    if (!settings_open(&file)) {
        return;
    }
    if (settings_get(&file, "color", value, sizeof(value))) {
        read_color(value, &background->color);
    }
    if (settings_get(&file, "size", value, sizeof(value))) {
        for (int i = 0; i < NUM_SIZES; i++) {
            background->size = strcmp(value, size_names[i]) == 0 ? (enum PictureSize) i : background->size;
        }
    }
    if (settings_get(&file, "picture", background->picture, sizeof(background->picture))) {
        add_drive(background->picture, file.path);
    }
}

bool background_save(const struct Background* background) {
    struct SettingsFile file;
    char digits[7] = { 0 };

    if (!settings_open(&file)) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        digits[i] = "0123456789ABCDEF"[background->color >> (20 - 4 * i) & 15];
    }
    settings_set(&file, "color", digits);
    settings_set(&file, "size", size_names[background->size]);
    settings_set(&file, "picture", background->picture[0] != '\0' ? without_drive(background->picture, file.path) : NULL);
    return settings_save(&file);
}

// ---- The picture ----

const char* background_read_picture(const struct Background* background, struct Picture* picture) {
    uint8_t* data;
    size_t size;
    const char* problem = room_read_file(background->picture, &data, &size);

    return problem != NULL ? problem : picture_read(data, size, picture);
}

uint32_t* background_draw(const struct Background* background, const struct Picture* picture, int width, int height) {
    uint32_t* pixels = room_take((size_t) width * height * sizeof(uint32_t));
    int to_width = width;
    int to_height = height;

    if (pixels == NULL) {
        return NULL;
    }
    for (int i = 0; i < width * height; i++) {
        pixels[i] = background->color;
    }
    if (picture == NULL) {
        return pixels;
    }

    // which part of the picture goes on which part of the desktop
    int from_width = picture->width;
    int from_height = picture->height;
    bool is_wider = (int64_t) from_width * height > (int64_t) from_height * width;
    if (background->size == SIZE_CENTER) {
        to_width = from_width = from_width < width ? from_width : width;
        to_height = from_height = from_height < height ? from_height : height;
    } else if (background->size == SIZE_FILL) {
        if (is_wider) {
            from_width = (int64_t) from_height * width / height;
        } else {
            from_height = (int64_t) from_width * height / width;
        }
    } else if (is_wider) {
        to_height = (int64_t) from_height * width / from_width;
    } else {
        to_width = (int64_t) from_width * height / from_height;
    }
    from_width = from_width > 0 ? from_width : 1;
    from_height = from_height > 0 ? from_height : 1;
    to_width = to_width > 0 ? to_width : 1;
    to_height = to_height > 0 ? to_height : 1;
    picture_scale(picture, (picture->width - from_width) / 2, (picture->height - from_height) / 2, from_width, from_height,
        pixels + (int64_t) (height - to_height) / 2 * width + (width - to_width) / 2, width, to_width, to_height);
    return pixels;
}

bool background_apply_saved() {
    struct Background background;
    struct Picture picture;
    uint32_t* pixels = NULL;
    int width;
    int height;

    if (!desktop_get_size(&width, &height)) {
        return false;
    }
    background_load(&background);
    desktop_set_background(background.color, NULL, 0, 0);
    if (background.picture[0] == '\0') {
        return true;
    }
    if (background_read_picture(&background, &picture) == NULL) {
        pixels = background_draw(&background, &picture, width, height);
    }
    return pixels != NULL && desktop_set_background(background.color, pixels, width, height);
}
