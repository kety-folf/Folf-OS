#include "sound_call.h"
#include "open_files.h"
#include "sound.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#define FRAME_SIZE 4

int64_t sound_call_get(uint64_t address, uint64_t size) {
    struct SoundDetails details = {
        .has_card = sound_has_card(),
        .volume = sound_volume(),
        .is_muted = sound_is_muted(),
        .queued = sound_queued(),
        .is_background = tasks_program(tasks_current())->is_background,
    };
    const char* name = sound_card_name();
    size_t length = strlen(name);

    memcpy(details.card, name, length < sizeof(details.card) ? length : sizeof(details.card) - 1);
    size = size < sizeof(details) ? size : sizeof(details);
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy((void*) address, &details, size);
    return 0;
}

int64_t sound_call_write(uint64_t address, uint64_t count, uint64_t can_wait) {
    uint64_t done = 0;

    if (!sound_has_card()) {
        return PROBLEM_NO_SOUND;
    }
    if (count > UINT32_MAX || address % sizeof(int16_t) != 0) {
        return PROBLEM_BAD_CALL;
    }
    while (done < count) {
        uint64_t length = count - done < SOUND_QUEUE ? count - done : SOUND_QUEUE;
        uint64_t place = address + done * FRAME_SIZE;

        // again each time, as the memory can change while this waits
        if (!user_memory_check(place, length * FRAME_SIZE, false)) {
            return PROBLEM_BAD_ADDRESS;
        }
        int64_t result = sound_write((const int16_t*) place, length);
        if (result < 0) {
            return done > 0 ? (int64_t) done : PROBLEM_TOO_MANY_SOUNDS;
        }
        done += result;
        if (!can_wait || tasks_is_interrupted()) {
            break;
        }
        if (done < count) {
            timer_rest();
        }
    }
    return done;
}

int64_t sound_call_change(uint64_t what, uint64_t value) {
    switch (what) {
        case SOUND_SET_VOLUME:
            if (value > SOUND_MOST_VOLUME) {
                return PROBLEM_BAD_CALL;
            }
            sound_set_volume(value, sound_is_muted());
            return 0;
        case SOUND_SET_MUTED:
            sound_set_volume(sound_volume(), value != 0);
            return 0;
        case SOUND_FORGET:
            sound_forget();
            return 0;
        default:
            return PROBLEM_BAD_CALL;
    }
}
