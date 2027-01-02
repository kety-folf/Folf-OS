#include "../lib/folder.h"
#include "../lib/paint.h"
#include "../lib/wave.h"
#include "../lib/words.h"

// Plays sound files, a part of Folf-OS. Without the desktop, and in the background, it only
// prints the name.

#define AT_ONCE 1024 // frames
#define WAIT 30 // ms, while there is enough to play
#define VOLUME_STEP 10
#define TEXT_SIZE 300

static struct Wave wave;
static char path[PATH_SIZE];
static struct SoundOptions options;
static uint64_t taken; // frames that the kernel has
static uint32_t queued; // and nobody has heard yet
static bool is_paused;
static bool is_background;
static bool is_at_end; // of the file

// What was read last, to go on at the right place after a pause
static struct SoundFrame history[SOUND_QUEUE + AT_ONCE];
#define HISTORY (sizeof(history) / sizeof(history[0]))
static uint64_t num_read;

static const char* start() {
    taken = 0;
    num_read = 0;
    is_paused = false;
    is_at_end = false;
    return wave_open(&wave, path);
}

// Give the kernel more, as long as it has room. Returns a problem below 0.
static int64_t feed() {
    while (!is_paused) {
        if (taken == num_read) {
            static struct SoundFrame next[AT_ONCE];
            size_t count = is_at_end ? 0 : wave_read(&wave, next, AT_ONCE);

            for (size_t i = 0; i < count; i++) {
                history[num_read++ % HISTORY] = next[i];
            }
            is_at_end = count < AT_ONCE;
            if (count == 0) {
                return 0;
            }
        }

        size_t first = taken % HISTORY;
        size_t count = num_read - taken < HISTORY - first ? num_read - taken : HISTORY - first;
        int64_t result = sound_play_now(history + first, count);
        if (result < 0) {
            return result;
        }
        taken += result;
        if ((size_t) result < count) {
            return 0;
        }
    }
    return 0;
}

static void look() {
    struct SoundDetails details;

    sound_details(&details);
    queued = details.queued;
    is_background = details.is_background;
}

static bool is_done() {
    return is_at_end && taken == num_read && queued == 0;
}

static void change_pause() {
    if (!is_paused) {
        look();
        sound_forget();
        taken -= queued; // they come again
        queued = 0;
    }
    is_paused = !is_paused;
}

static void start_again() {
    sound_forget();
    wave_close(&wave);
    start();
}

static void change_volume(int step) {
    int volume = options.volume + step;

    options.volume = volume < 0 ? 0 : volume > SOUND_MOST_VOLUME ? SOUND_MOST_VOLUME : volume;
    options.is_muted = false;
    sound_use(&options);
    sound_save(&options);
}

// ---- The window ----

static uint64_t get_time(uint64_t frames) {
    return frames * 1000 / SOUND_RATE;
}

static void draw() {
    char text[TEXT_SIZE] = "";
    uint64_t heard = taken - queued;
    int width = paint_width - 4 * CELL_WIDTH;
    int column = 2;

    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    paint_fill(0, 0, paint_width, 2 * CELL_HEIGHT + 8, PAINT_CHOSEN);
    paint_text_in(2 * CELL_WIDTH, 12, width, path_name(path), PAINT_LIGHT);

    add_time(text, TEXT_SIZE, get_time(heard));
    add_text(text, TEXT_SIZE, " of ");
    add_time(text, TEXT_SIZE, get_time(wave.frames));
    add_text(text, TEXT_SIZE, is_paused ? "  (paused)" : is_done() ? "  (done)" : "");
    paint_text(2 * CELL_WIDTH, 4 * CELL_HEIGHT, text, PAINT_TEXT);
    paint_box(2 * CELL_WIDTH, 5 * CELL_HEIGHT + 4, width, CELL_HEIGHT, true);
    if (wave.frames > 0 && width > 4) {
        uint64_t part = heard < wave.frames ? heard : wave.frames;

        paint_fill(2 * CELL_WIDTH + 2, 5 * CELL_HEIGHT + 6, part * (width - 4) / wave.frames, CELL_HEIGHT - 4, PAINT_CHOSEN);
    }

    column = paint_button(column, 7, is_paused ? "Play" : "Pause", ' ', !is_done()) + 1;
    column = paint_button(column, 7, "Start again", 's', true) + 1;
    column = paint_button(column, 7, "-", '-', options.volume > 0) + 1;
    column = paint_button(column, 7, "+", '+', options.volume < SOUND_MOST_VOLUME) + 1;
    text[0] = '\0';
    add_text(text, TEXT_SIZE, options.is_muted ? "Sound is off" : "Volume ");
    if (!options.is_muted) {
        add_number(text, TEXT_SIZE, options.volume);
        add_text(text, TEXT_SIZE, "%");
    }
    paint_text(column * CELL_WIDTH, 7 * CELL_HEIGHT + 8, text, PAINT_TEXT);
    paint_show();
}

// Returns a problem, or 0 once it is closed.
static int64_t show() {
    uint64_t shown = UINT64_MAX;
    int64_t problem = 0;
    bool was_done = false;

    while (problem >= 0) {
        problem = feed();
        look();

        if (is_background) { // since Ctrl+Z, and then bg
            if (is_done()) {
                return 0;
            }
            sleep_ms(WAIT);
            continue;
        }

        uint64_t now = get_time(taken - queued) / 250;
        if (now != shown || was_done != is_done()) {
            shown = now;
            was_done = is_done();
            draw();
        }
        int key = paint_read_key_within(WAIT);
        switch (key) {
            case KEY_ESCAPE: case 'q': sound_forget(); return 0;
            case ' ': case 'p':
                if (!is_done()) {
                    change_pause();
                }
                break;
            case 's': case '0': start_again(); break;
            case '+': case '=': case KEY_UP: change_volume(VOLUME_STEP); break;
            case '-': case KEY_DOWN: change_volume(-VOLUME_STEP); break;
            case KEY_CHANGED:
                if (!paint_start()) {
                    return 0;
                }
                break;
            default: continue;
        }
        shown = UINT64_MAX;
    }
    return problem;
}

// Returns a problem, or 0 at the end.
static int64_t play_without_window(const struct SoundDetails* details) {
    char text[TEXT_SIZE] = "Playing ";

    add_text(text, TEXT_SIZE, path_name(path));
    add_text(text, TEXT_SIZE, ", ");
    add_time(text, TEXT_SIZE, get_time(wave.frames));
    add_text(text, TEXT_SIZE, details->is_background ? "\n" : ". Ctrl+C stops.\n");
    print(text);
    while (true) {
        int64_t problem = feed();

        look();
        if (problem < 0 || is_done()) {
            return problem;
        }
        sleep_ms(WAIT);
    }
}

static int fail(const char* problem) {
    print("Can't play this: ");
    print(problem);
    print("\n");
    return 1;
}

int main(int argc, char** argv) {
    struct SoundDetails details;
    int width;
    int height;

    if (argc != 2) {
        print("Usage: play file.wav\n");
        return 1;
    }
    if (!sound_details(&details)) {
        print("This needs a newer Folf-OS.\n");
        return 1;
    }
    options = (struct SoundOptions) { .volume = details.volume, .is_muted = details.is_muted };
    if (!full_path(argv[1], path)) {
        return fail("there is no such file");
    }
    const char* problem = start();
    if (problem != NULL) {
        return fail(problem);
    }

    bool has_window = !details.is_background && desktop_get_size(&width, &height) && window_start() && paint_start();
    int64_t result = has_window ? show() : play_without_window(&details);
    if (result < 0) {
        return fail(sound_problem(result));
    }
    return 0;
}
