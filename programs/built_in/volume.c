#include "../lib/sound.h"
#include "../lib/words.h"

// Shows or changes the volume, a part of Folf-OS. Settings has a page for it too.

#define TEXT_SIZE 80

static void print_volume(const struct SoundDetails* details) {
    char text[TEXT_SIZE] = "Volume: ";

    add_number(text, TEXT_SIZE, details->volume);
    add_text(text, TEXT_SIZE, details->is_muted ? "%, and the sound is off\n" : "%\n");
    print(text);
    if (!details->has_card) {
        print("No sound card was found.\n");
    }
}

int main(int argc, char** argv) {
    struct SoundDetails details;
    struct SoundOptions options;
    int64_t volume;

    if (!sound_details(&details)) {
        print("This needs a newer Folf-OS.\n");
        return 1;
    }
    if (argc == 1) {
        print_volume(&details);
        return 0;
    }

    options = (struct SoundOptions) { .volume = details.volume, .is_muted = details.is_muted };
    if (argc == 2 && strcmp(argv[1], "on") == 0) {
        options.is_muted = false;
    } else if (argc == 2 && strcmp(argv[1], "off") == 0) {
        options.is_muted = true;
    } else if (argc == 2 && read_number(argv[1], &volume) && volume >= 0 && volume <= SOUND_MOST_VOLUME) {
        options.volume = volume;
        options.is_muted = false;
    } else {
        print("Usage: volume | volume 0 to 100 | volume on | volume off\n");
        return 1;
    }
    if (!sound_use(&options)) {
        print("That didn't work.\n");
        return 1;
    }
    bool is_saved = sound_save(&options);
    sound_details(&details);
    print_volume(&details);
    if (!is_saved) {
        print("Couldn't save this for next time.\n");
    }
    return 0;
}
