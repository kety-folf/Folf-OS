#include "pages.h"
#include "sound.h"
#include "window.h"
#include "words.h"

#define VOLUME_STEP 10
#define NUM_STEPS (SOUND_MOST_VOLUME / VOLUME_STEP + 1)
#define KEY_FIRST_STEP 1000
#define STEP_COLUMNS 3

static const char* message;

// A tone that gets quieter, for half a second
static void play_test() {
    static struct SoundFrame frames[SOUND_RATE / 2];
    int count = sizeof(frames) / sizeof(frames[0]);

    for (int i = 0; i < count; i++) {
        int place = i * 440 % SOUND_RATE; // a triangle with 440 Hz
        int height = place < SOUND_RATE / 2 ? place * 4 - SOUND_RATE : 3 * SOUND_RATE - place * 4;

        frames[i].left = (int64_t) height * 12000 / SOUND_RATE * (count - i) / count;
        frames[i].right = frames[i].left;
    }
    sound_forget();
    int64_t result = sound_play(frames, count);
    message = result < 0 ? sound_problem(result) : NULL;
}

static void draw(const struct SoundDetails* details, const struct SoundOptions* options) {
    char text[16] = "";
    int column;

    window_clear("Settings - sound");
    window_text(1, 2, "Card", LIGHT_GRAY, BLACK);
    window_text(12, 2, details->has_card ? details->card : "None was found", WHITE, BLACK);
    window_text(1, 4, "Volume", LIGHT_GRAY, BLACK);
    for (int i = 0; i < NUM_STEPS; i++) {
        bool is_on = i * VOLUME_STEP <= options->volume && !options->is_muted;

        window_text(12 + i * STEP_COLUMNS, 4, "  ", WHITE, is_on ? GREEN : BLUE);
        window_area(12 + i * STEP_COLUMNS, 4, STEP_COLUMNS, 1, KEY_FIRST_STEP + i);
    }
    add_number(text, sizeof(text), options->volume);
    add_text(text, sizeof(text), "%");
    window_text(13 + NUM_STEPS * STEP_COLUMNS, 4, text, WHITE, BLACK);
    window_text(1, 6, "Sound", LIGHT_GRAY, BLACK);
    column = window_button(12, 6, "On", 'o', !options->is_muted);
    window_button(column, 6, "Off", 'f', options->is_muted);
    column = window_button(1, 8, "Test", 't', false);
    window_button(column, 8, "Back", KEY_ESCAPE, false);
    window_row(window_rows - 1, message != NULL ? message : "Left and right change the volume. Esc goes back.", message != NULL ? YELLOW : LIGHT_GRAY, BLACK);
    window_show();
}

void sound_show() {
    struct SoundDetails details;
    struct SoundOptions options;

    message = NULL;
    while (true) {
        sound_details(&details); // another program can change it too
        options = (struct SoundOptions) { .volume = details.volume, .is_muted = details.is_muted };
        draw(&details, &options);

        int key = window_read_key();
        int volume = options.volume;
        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (key == 't') {
            play_test();
            continue;
        }
        if (key == KEY_LEFT || key == '-') {
            volume -= VOLUME_STEP;
        } else if (key == KEY_RIGHT || key == '+' || key == '=') {
            volume += VOLUME_STEP;
        } else if (key >= KEY_FIRST_STEP && key < KEY_FIRST_STEP + NUM_STEPS) {
            volume = (key - KEY_FIRST_STEP) * VOLUME_STEP;
        } else if (key != 'o' && key != 'f') {
            continue;
        }
        options.volume = volume < 0 ? 0 : volume > SOUND_MOST_VOLUME ? SOUND_MOST_VOLUME : volume;
        options.is_muted = key == 'f';
        bool is_used = sound_use(&options);
        message = !is_used ? "That didn't work." : sound_save(&options) ? NULL : "Couldn't save this for next time.";
    }
}
