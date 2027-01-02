#include "sound.h"
#include "settings_file.h"
#include "words.h"

#define CALL_CHANGE 89 // see src/impl/kernel/system_calls.c
#define CHANGE_VOLUME 0
#define CHANGE_MUTED 1
#define NORMAL_VOLUME 70

void sound_load(struct SoundOptions* options) {
    struct SettingsFile file;
    char value[8];
    int64_t volume;

    *options = (struct SoundOptions) { .volume = NORMAL_VOLUME };
    if (!settings_open(&file)) {
        return;
    }
    if (settings_get(&file, "volume", value, sizeof(value)) && read_number(value, &volume) && volume >= 0 && volume <= SOUND_MOST_VOLUME) {
        options->volume = volume;
    }
    options->is_muted = settings_get(&file, "sound", value, sizeof(value)) && strcmp(value, "off") == 0;
}

bool sound_save(const struct SoundOptions* options) {
    struct SettingsFile file;
    char volume[8] = "";

    if (!settings_open(&file)) {
        return false;
    }
    add_number(volume, sizeof(volume), options->volume);
    settings_set(&file, "volume", volume);
    settings_set(&file, "sound", options->is_muted ? "off" : NULL);
    return settings_save(&file);
}

bool sound_use(const struct SoundOptions* options) {
    return system_call(CALL_CHANGE, CHANGE_VOLUME, options->volume, 0) == 0
        && system_call(CALL_CHANGE, CHANGE_MUTED, options->is_muted, 0) == 0;
}
