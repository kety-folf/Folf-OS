#include "folder.h"
#include "picture.h"

#define NAMES_SIZE 32768
#define KEY_ITEM 1000 // and the number of the item

struct Item folder_items[MAX_FOLDER_ITEMS];
int num_folder_items;
static char names[NAMES_SIZE];

static char small(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

// Folders first, and then by name
static bool is_before(const struct Item* a, const struct Item* b) {
    const char* x = a->name;
    const char* y = b->name;

    if (a->is_folder != b->is_folder) {
        return a->is_folder;
    }
    while (*x != '\0' && small(*x) == small(*y)) {
        x++;
        y++;
    }
    return (uint8_t) small(*x) < (uint8_t) small(*y);
}

int64_t folder_read(const char* path) {
    static struct FolderItem found;
    size_t used = 0;
    int64_t result;

    num_folder_items = 0;
    found.next = 0;
    while ((result = folder_next(path, &found)) == 1) {
        size_t size = strlen(found.name) + 1;
        struct Item item = { .is_folder = found.is_folder, .name = names + used };
        int place = num_folder_items;

        if (!item.is_folder && !picture_is_name(found.name)) {
            continue;
        }
        if (num_folder_items == MAX_FOLDER_ITEMS || size > NAMES_SIZE - used) {
            return 0; // show what fits
        }
        memcpy(names + used, found.name, size);
        used += size;
        for (; place > 0 && is_before(&item, &folder_items[place - 1]); place--) {
            folder_items[place] = folder_items[place - 1];
        }
        folder_items[place] = item;
        num_folder_items++;
    }
    return result;
}

const char* path_name(const char* path) {
    const char* name = path;

    for (; *path != '\0'; path++) {
        if (*path == '/') {
            name = path + 1;
        }
    }
    return name;
}

bool folder_go(char path[PATH_SIZE], const char* name) {
    size_t length = strlen(path);
    size_t size = strlen(name);

    if (strcmp(name, "..") == 0) {
        size_t end = path_name(path) - path; // after the slash
        if (path[end] == '\0') {
            path[0] = '\0'; // the top of a drive
        } else {
            path[end > 1 && path[end - 2] != ':' ? end - 1 : end] = '\0';
        }
        return true;
    }
    if (length + size + 3 > PATH_SIZE) {
        return false;
    }
    if (length == 0) {
        memcpy(path, name, size);
        memcpy(path + size, ":/", 3);
        return true;
    }
    if (path[length - 1] != '/') {
        path[length++] = '/';
    }
    memcpy(path + length, name, size + 1);
    return true;
}

static int find_item(const char* name) {
    for (int i = 0; i < num_folder_items; i++) {
        if (strcmp(folder_items[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static void draw_list(const char* title, const char* path, const char* problem, int selected, int* top) {
    int room = window_rows - 3;
    bool has_up = path[0] != '\0';

    window_clear(title);
    window_row(1, has_up ? path : "Drives", YELLOW, BLACK);
    *top = selected < *top ? selected : selected >= *top + room ? selected - room + 1 : *top;
    for (int i = 0; i < room; i++) {
        int number = *top + i; // -1 is the folder above
        bool is_up = number < 0;

        if (number >= num_folder_items) {
            break;
        }
        const char* name = is_up ? ".. (the folder above)" : folder_items[number].name;
        enum Color color = is_up || folder_items[number].is_folder ? LIGHT_CYAN : WHITE;
        window_row(2 + i, name, color, number == selected ? BLUE : BLACK);
        if (!is_up && folder_items[number].is_folder) {
            window_text(1 + strlen(name), 2 + i, path[0] == '\0' ? ":" : "/", color, number == selected ? BLUE : BLACK);
        }
        window_area(0, 2 + i, window_columns, 1, KEY_ITEM + number);
    }
    if (problem != NULL || num_folder_items == 0) {
        window_text(1, 2 + has_up, problem != NULL ? problem : "No pictures here (PNG, JPEG or BMP).", LIGHT_GRAY, BLACK);
    }
    int column = window_button(1, window_rows - 1, "Open", '\n', false);
    column = window_button(column, window_rows - 1, "Up", '\b', false);
    window_button(column, window_rows - 1, "Close", KEY_ESCAPE, false);
    window_show();
}

bool folder_choose(const char* title, char path[PATH_SIZE]) {
    char chosen[PATH_SIZE] = "";
    int selected = 0;
    int top = -1;
    bool is_new = true;
    const char* problem = NULL;

    // start at a picture, if the path is one
    if (picture_is_name(path)) {
        memcpy(chosen, path_name(path), strlen(path_name(path)) + 1);
        folder_go(path, "..");
    }
    while (true) {
        int first = path[0] != '\0' ? -1 : 0;

        if (is_new) {
            problem = folder_read(path) < 0 ? "Can't open this folder." : NULL;
            selected = find_item(chosen);
            selected = selected >= 0 ? selected : num_folder_items > 0 ? 0 : first;
            top = first;
            is_new = false;
        }
        draw_list(title, path, problem, selected, &top);

        int key = window_read_key();
        int page = window_rows - 4;
        if (key >= KEY_ITEM - 1 && key < KEY_ITEM + num_folder_items) {
            selected = key - KEY_ITEM;
            key = '\n';
        }
        if (key == KEY_ESCAPE || key == 'q') {
            return false;
        }
        if (key == '\b' || (key == '\n' && selected < 0)) {
            if (path[0] != '\0') {
                // select the folder that we came from
                const char* name = path_name(path);
                size_t length = strlen(name) > 0 ? strlen(name) : strlen(path) - 2;
                memcpy(chosen, strlen(name) > 0 ? name : path, length);
                chosen[length] = '\0';
                folder_go(path, "..");
                is_new = true;
            }
        } else if (key == '\n' && selected < num_folder_items) {
            const struct Item* item = &folder_items[selected];
            bool is_folder = item->is_folder;

            if (folder_go(path, item->name)) {
                if (!is_folder) {
                    return true;
                }
                chosen[0] = '\0';
                is_new = true;
            }
        } else if (key == KEY_UP) {
            selected--;
        } else if (key == KEY_DOWN) {
            selected++;
        } else if (key == KEY_PAGE_UP) {
            selected -= page;
        } else if (key == KEY_PAGE_DOWN) {
            selected += page;
        } else if (key == KEY_HOME) {
            selected = first;
        } else if (key == KEY_END) {
            selected = num_folder_items;
        }
        if (!is_new) {
            selected = selected >= num_folder_items ? num_folder_items - 1 : selected;
            selected = selected < first ? first : selected;
        }
    }
}
