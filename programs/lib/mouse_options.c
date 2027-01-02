#include "mouse_options.h"
#include "settings_file.h"

#define NORMAL_SPEED 3
#define CALL_MOUSE 69 // see src/impl/kernel/system_calls.c

void mouse_load(struct MouseOptions* options) {
    struct SettingsFile file;
    char value[8];

    *options = (struct MouseOptions) { .speed = NORMAL_SPEED };
    if (!settings_open(&file)) {
        return;
    }
    if (settings_get(&file, "mouse_speed", value, sizeof(value)) && value[0] >= '1' && value[0] < '1' + MOUSE_SPEEDS && value[1] == '\0') {
        options->speed = value[0] - '0';
    }
    options->is_wheel_reversed = settings_get(&file, "mouse_wheel", value, sizeof(value)) && strcmp(value, "other") == 0;
    options->is_left_handed = settings_get(&file, "mouse_hand", value, sizeof(value)) && strcmp(value, "left") == 0;
}

bool mouse_save(const struct MouseOptions* options) {
    struct SettingsFile file;
    char speed[2] = { '0' + options->speed, '\0' };

    if (!settings_open(&file)) {
        return false;
    }
    settings_set(&file, "mouse_speed", speed);
    settings_set(&file, "mouse_wheel", options->is_wheel_reversed ? "other" : NULL);
    settings_set(&file, "mouse_hand", options->is_left_handed ? "left" : NULL);
    return settings_save(&file);
}

bool mouse_use(const struct MouseOptions* options) {
    return system_call(CALL_MOUSE, options->speed, options->is_wheel_reversed, options->is_left_handed) == 0;
}
