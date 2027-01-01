#include "background.h"
#include "folder.h"
#include "room.h"

#define NORMAL_COLOR 0x1F6F78 // also in src/impl/kernel/background.c
#define FILE_SIZE 1024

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

static bool get_settings_path(char path[PATH_SIZE]) {
    return full_path(NULL, path) && folder_go(path, "settings.txt");
}

// Each line is a name, a space and a value.
static void use_line(struct Background* background, char* line) {
    char* value = line;

    while (*value != '\0' && *value != ' ') {
        value++;
    }
    if (*value == '\0') {
        return;
    }
    *value++ = '\0';
    if (strcmp(line, "color") == 0) {
        read_color(value, &background->color);
    } else if (strcmp(line, "picture") == 0 && strlen(value) < PATH_SIZE) {
        memcpy(background->picture, value, strlen(value) + 1);
    } else if (strcmp(line, "size") == 0) {
        for (int i = 0; i < NUM_SIZES; i++) {
            background->size = strcmp(value, size_names[i]) == 0 ? (enum PictureSize) i : background->size;
        }
    }
}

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
    char path[PATH_SIZE];
    char text[FILE_SIZE];

    memset(background, 0, sizeof(*background));
    background->color = NORMAL_COLOR;
    int file = get_settings_path(path) ? file_open(path) : -1;
    if (file < 0) {
        return;
    }
    int64_t size = file_read(file, text, sizeof(text) - 1);
    file_close(file);

    char* line = text;
    for (int64_t i = 0; i < size; i++) {
        if (text[i] == '\n' || text[i] == '\r') {
            text[i] = '\0';
            use_line(background, line);
            line = text + i + 1;
        }
    }
    add_drive(background->picture, path);
}

static size_t add(char* text, size_t length, const char* more) {
    memcpy(text + length, more, strlen(more));
    return length + strlen(more);
}

bool background_save(const struct Background* background) {
    char path[PATH_SIZE];
    char text[FILE_SIZE];
    char digits[7] = { 0 };
    size_t length = 0;

    if (!get_settings_path(path)) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        digits[i] = "0123456789ABCDEF"[background->color >> (20 - 4 * i) & 15];
    }
    length = add(text, length, "color ");
    length = add(text, length, digits);
    length = add(text, length, "\nsize ");
    length = add(text, length, size_names[background->size]);
    length = add(text, length, "\n");
    if (background->picture[0] != '\0') {
        length = add(text, length, "picture ");
        length = add(text, length, without_drive(background->picture, path));
        length = add(text, length, "\n");
    }

    file_remove(path); // a new file can't have the name of an old one
    int file = file_create(path);
    if (file < 0) {
        return false;
    }
    bool is_written = file_write(file, text, length) == (int64_t) length;
    return file_close(file) >= 0 && is_written;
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
