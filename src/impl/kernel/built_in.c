#include "built_in.h"
#include "string.h"

#include <stddef.h>

// From built_in_files.asm
extern const uint8_t settings_start[];
extern const uint8_t settings_end[];
extern const uint8_t pictures_start[];
extern const uint8_t pictures_end[];
extern const uint8_t files_start[];
extern const uint8_t files_end[];
extern const uint8_t pcinfo_start[];
extern const uint8_t pcinfo_end[];
extern const uint8_t taskmanager_start[];
extern const uint8_t taskmanager_end[];
extern const uint8_t disks_start[];
extern const uint8_t disks_end[];
extern const uint8_t play_start[];
extern const uint8_t play_end[];
extern const uint8_t volume_start[];
extern const uint8_t volume_end[];
extern const uint8_t x11_start[];
extern const uint8_t x11_end[];
extern const uint8_t edit_start[];
extern const uint8_t edit_end[];
extern const uint8_t certificates_start[];
extern const uint8_t certificates_end[];

static const struct {
    const char* name;
    const char* title;
    const uint8_t* start;
    const uint8_t* end;
} programs[] = {
    { "settings", "Settings", settings_start, settings_end },
    { "pictures", "Pictures", pictures_start, pictures_end },
    { "files", "Files", files_start, files_end },
    { "pcinfo", "PC info", pcinfo_start, pcinfo_end },
    { "taskmanager", "Task manager", taskmanager_start, taskmanager_end },
    { "edit", "Text editor", edit_start, edit_end },
    { "disks", "Disks", disks_start, disks_end },
    { "play", "Sound", play_start, play_end },
    { "volume", "Volume", volume_start, volume_end },
    { "x11", "Windows of Linux programs", x11_start, x11_end },
};

const uint8_t* built_in_certificates(uint32_t* size) {
    *size = certificates_end - certificates_start;
    return certificates_start;
}

const char* built_in_title(const char* name) {
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        if (same_name(programs[i].name, name)) {
            return programs[i].title;
        }
    }
    return name;
}

bool built_in_find(const char* name, const uint8_t** data, uint32_t* size) {
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        if (same_name(programs[i].name, name)) {
            *data = programs[i].start;
            *size = programs[i].end - programs[i].start;
            return true;
        }
    }

    return false;
}
