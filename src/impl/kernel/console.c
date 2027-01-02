#include "console.h"
#include "canvas.h"
#include "boot_info.h"
#include "pages.h"
#include "paging.h"
#include "print.h"
#include "string.h"
#include "text_screen.h"
#include "tasks.h"

#define TEXT_SCREEN ((uint16_t*) 0xB8000ull)

static struct Console main_console;
static struct Console background;
static struct Console* others[MAX_CONSOLES]; // they get their memory when they are first needed
static struct Console* volatile focused = &main_console;
static bool is_crashing = false;

#define EMPTY_CELL (' ' | PRINT_COLOR_WHITE << 8)

void console_init() {
    struct Console* console = &main_console;
    struct Graphics graphics;

    background.is_used = true;
    background.cells = background.memory;
    background.stride = VGA_WIDTH;
    background.columns = VGA_WIDTH;
    background.rows = VGA_HEIGHT;

    console->is_used = true;
    console->cells = TEXT_SCREEN;
    if (boot_info_get_screen(&graphics)) {
        console->cells = console->memory;
        vga_read_font();
        if (graphics.width >= TEXT_SCREEN_MIN_WIDTH && graphics.height >= TEXT_SCREEN_MIN_HEIGHT
            && paging_speed_up_screen((uint64_t) graphics.memory, (uint64_t) graphics.row_length * graphics.height * sizeof(uint32_t))) {
            text_screen_start(&graphics);
        }
    }
    console->stride = VGA_WIDTH;
    console->columns = VGA_WIDTH;
    console->rows = VGA_HEIGHT;
}

struct Console* console_main() {
    return &main_console;
}

struct Console* console_background() {
    return &background;
}

struct Console* console_current() {
    const struct Task* task = tasks_current();

    return is_crashing || task == NULL || task->console == NULL ? &main_console : task->console;
}

struct Console* console_open() {
    static uint32_t last_id = 0;

    for (int i = 1; i < MAX_CONSOLES; i++) {
        if (others[i] == NULL) {
            others[i] = pages_alloc((sizeof(struct Console) + PAGE_SIZE - 1) / PAGE_SIZE);
            if (others[i] == NULL) {
                return NULL;
            }
            others[i]->is_used = false;
        }
        struct Console* console = others[i];

        if (!console->is_used) {
            memset(console, 0, sizeof(*console));
            console->is_used = true;
            console->id = ++last_id;
            console->cells = console->memory;
            console->stride = CONSOLE_MAX_COLUMNS;
            console->columns = VGA_WIDTH;
            console->rows = VGA_HEIGHT;
            for (int cell = 0; cell < CONSOLE_MAX_COLUMNS * CONSOLE_MAX_ROWS; cell++) {
                console->cells[cell] = EMPTY_CELL;
            }
            return console;
        }
    }

    return NULL;
}

int console_number(const struct Console* console) {
    for (int i = 1; i < MAX_CONSOLES; i++) {
        if (console != NULL && others[i] == console) {
            return i;
        }
    }
    return console == &background ? MAX_CONSOLES : 0;
}

#define KEEP_FREE_PAGES 256 // 1 MB for everything else

static uint64_t count_pixel_pages(const struct ConsoleBox* box) {
    uint64_t size = (uint64_t) box->columns * FONT_WIDTH * box->rows * FONT_HEIGHT * sizeof(uint32_t);

    return (size + PAGE_SIZE - 1) / PAGE_SIZE;
}

void console_remove_pixels(struct Console* console) {
    if (console->pixels != NULL) {
        pages_free(console->pixels, count_pixel_pages(&console->pixels_box));
        console->pixels = NULL;
    }
}

bool console_show_pixels(const struct ConsoleBox* box, const uint32_t* pixels) {
    struct Console* console = console_current();
    uint64_t num_pages = count_pixel_pages(box);

    console_remove_pixels(console);
    if (pages_available_for_kernel() < num_pages + KEEP_FREE_PAGES) {
        return false;
    }
    console->pixels = pages_alloc(num_pages);
    if (console->pixels == NULL) {
        return false;
    }
    memcpy(console->pixels, pixels, (uint64_t) box->columns * FONT_WIDTH * box->rows * FONT_HEIGHT * sizeof(uint32_t));
    console->pixels_box = *box;
    console->pixels_owner = tasks_current();
    console->pixels_version = console->pixels_version == UINT32_MAX ? 1 : console->pixels_version + 1;
    return true;
}

void console_release(struct Console* console) {
    console_remove_pixels(console);
    console->is_used = false;
}

static void clear_rows(struct Console* console, int start, int end) {
    for (int cell = start * console->stride; cell < end * console->stride; cell++) {
        console->cells[cell] = EMPTY_CELL;
    }
}

// Remove a command that is being typed. It comes back at once, so that it breaks
// into lines at the new place.
static void remove_command(struct Console* console) {
    struct Input* input = &console->input;
    int rows_above = (input->start_column + (int) input->length) / console->columns;

    if (input->prompt == NULL || input->is_covered) {
        return;
    }
    int start = console->row > rows_above ? console->row - rows_above : 0;
    clear_rows(console, start, console->row + 1);
    console->row = start;
    console->column = 0;
    input->is_covered = true;
    input->covered_time = 0;
}

void console_resize(struct Console* console, int columns, int rows) {
    console_remove_pixels(console); // the program puts it at a new place
    if (columns != console->columns) {
        remove_command(console);
    }
    if (console->column >= columns) {
        console->column = 0;
        console->row++;
    }

    int lost = console->row - rows + 1;
    if (lost > 0) {
        for (int cell = 0; cell < (console->rows - lost) * console->stride; cell++) {
            console->cells[cell] = console->cells[cell + lost * console->stride];
        }
        clear_rows(console, console->rows - lost, console->rows);
        console->row -= lost;
    }
    if (rows < console->rows) {
        clear_rows(console, rows, console->rows);
    }
    console->columns = columns;
    console->rows = rows;
}

struct Console* console_focused() {
    return focused;
}

void console_focus(struct Console* console) {
    focused = console;
}

static bool is_on_video_card(const struct Console* console) {
    return console->cells == TEXT_SCREEN;
}

void console_move_main(bool to_memory) {
    struct Console* console = &main_console;
    uint16_t* old = console->cells;

    if (text_screen_exists()) {
        text_screen_show(!to_memory);
        return;
    }
    console->cells = to_memory ? console->memory : TEXT_SCREEN;
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        console->cells[i] = old[i];
    }
    print_show_cursor();
}

void console_start_crash() {
    is_crashing = true;
    main_console.is_game_shown = false;
}

bool console_is_crashing() {
    return is_crashing;
}

void console_get_picture(const struct Console* console, struct ConsolePicture* picture) {
    // not while its program is in the background
    bool has_pixels = console->pixels != NULL && !console->is_game_shown && console->pixels_owner == console->foreground;

    *picture = (struct ConsolePicture) {
        .cells = console->is_game_shown ? console->game_cells : console->cells,
        .stride = console->is_game_shown ? VGA_WIDTH : console->stride,
        .columns = console->is_game_shown ? VGA_WIDTH : console->columns,
        .rows = console->is_game_shown ? VGA_HEIGHT : console->rows,
        .is_game = console->is_game_shown,
        .font = console->is_game_shown ? console->game_font : vga_font(),
        .font_version = console->font_version,
        .cursor = console->is_game_shown || (console->foreground != NULL && console->foreground->hides_cursor) ? -1 : console->column + console->stride * console->row,
        .pixels = has_pixels ? console->pixels : NULL,
        .pixels_box = console->pixels_box,
        .pixels_version = has_pixels ? console->pixels_version : 0,
    };
}

// ---- Games ----

void console_start_game() {
    struct Console* console = console_current();

    console->had_game = true;
    if (is_on_video_card(console)) {
        vga_start_game();
        return;
    }
    memcpy(console->game_font, vga_font(), sizeof(console->game_font));
    memset(console->game_cells, 0, sizeof(console->game_cells));
    console->font_version++;
    console->is_game_shown = true;
}

void console_end_game() {
    struct Console* console = console_current();

    if (is_on_video_card(console)) {
        vga_end_game();
    } else if (console->is_game_shown) {
        console->is_game_shown = false;
        console->font_version++;
    }
}

void console_show_game(const uint16_t cells[VGA_WIDTH * VGA_HEIGHT]) {
    struct Console* console = console_current();

    if (is_on_video_card(console)) {
        vga_show(cells);
    } else {
        memcpy(console->game_cells, cells, sizeof(console->game_cells));
    }
}

void console_set_character(uint8_t character, const uint8_t rows[VGA_CHARACTER_SIZE]) {
    struct Console* console = console_current();

    if (is_on_video_card(console)) {
        vga_set_character(character, rows);
    } else {
        memcpy(console->game_font[character], rows, VGA_CHARACTER_SIZE);
        console->font_version++;
    }
}
