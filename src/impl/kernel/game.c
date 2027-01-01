#include "game.h"
#include "console.h"
#include "keyboard.h"
#include "memory.h"
#include "open_files.h"
#include "program.h"
#include "speaker.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

#define NUM_CHARACTERS 256
#define MIN_FREQUENCY 20
#define MAX_FREQUENCY 20000
#define MAX_BEEP 5000

// Kept for each game, to show it again after Ctrl+Z and fg.
struct Game {
    bool has_screen;
    uint16_t cells[VGA_WIDTH * VGA_HEIGHT];
    uint8_t characters[NUM_CHARACTERS][VGA_CHARACTER_SIZE];
    bool is_changed[NUM_CHARACTERS];
};

static bool is_foreground() {
    return tasks_current() == tasks_foreground();
}

// Get the current program's game, or NULL if there is no memory for it.
static struct Game* get_game() {
    struct Task* task = tasks_current();

    if (task->game == NULL) {
        task->game = memory_alloc(sizeof(struct Game));
        if (is_foreground()) {
            keyboard_forget_typed();
        }
    }
    return task->game;
}

static void show_everything(const struct Game* game) {
    console_start_game();
    for (int i = 0; i < NUM_CHARACTERS; i++) {
        if (game->is_changed[i]) {
            console_set_character(i, game->characters[i]);
        }
    }
    console_show_game(game->cells);
}

int64_t game_show(uint64_t address) {
    struct Game* game = get_game();

    if (game == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    if (address != 0 && !user_memory_check(address, sizeof(game->cells), false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    while (!program_take_foreground()) {
        if (tasks_current()->is_stop_wanted) {
            return 0;
        }
        timer_rest();
    }

    if (address == 0) {
        game->has_screen = false;
        console_end_game();
        return 0;
    }

    memcpy(game->cells, (const void*) address, sizeof(game->cells));
    if (game->has_screen) {
        console_show_game(game->cells);
    } else {
        game->has_screen = true;
        show_everything(game);
    }
    return 0;
}

int64_t game_set_characters(uint64_t first, uint64_t count, uint64_t address) {
    struct Game* game = get_game();

    if (game == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    if (first >= NUM_CHARACTERS || count > NUM_CHARACTERS - first) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(address, count * VGA_CHARACTER_SIZE, false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    memcpy(game->characters[first], (const void*) address, count * VGA_CHARACTER_SIZE);
    for (uint64_t i = first; i < first + count; i++) {
        game->is_changed[i] = true;
        if (game->has_screen && is_foreground()) {
            console_set_character(i, game->characters[i]);
        }
    }
    return 0;
}

int64_t game_next_key() {
    if (get_game() == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    return is_foreground() ? keyboard_next_key() : 0;
}

int64_t game_is_key_down(uint64_t key) {
    return is_foreground() && key < 256 && keyboard_is_down(key);
}

int64_t game_beep(uint64_t frequency, uint64_t milliseconds) {
    if (frequency < MIN_FREQUENCY || frequency > MAX_FREQUENCY || milliseconds > MAX_BEEP) {
        return PROBLEM_BAD_CALL;
    }
    if (is_foreground() && console_current() == console_focused()) {
        speaker_play(frequency, milliseconds);
    }
    return 0;
}

void game_switch() {
    const struct Game* game = tasks_foreground()->game;

    speaker_stop();
    if (game != NULL) {
        keyboard_forget_typed();
    }
    if (game != NULL && game->has_screen) {
        show_everything(game);
    } else {
        console_end_game();
    }
}

void game_end() {
    struct Task* task = tasks_current();

    if (is_foreground()) {
        speaker_stop();
        if (task->game != NULL) {
            console_end_game();
            keyboard_forget_typed(); // the shell must not get the game's keys
        }
    }
    memory_free(task->game);
    task->game = NULL;
}
