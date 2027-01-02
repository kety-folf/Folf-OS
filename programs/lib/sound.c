#include "sound.h"
#include "files.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_SOUND 87
#define CALL_PLAY 88
#define CALL_CHANGE 89
#define CHANGE_FORGET 2

#define PROBLEM_BAD_CALL -53
#define PROBLEM_NO_SOUND -67
#define PROBLEM_TOO_MANY_SOUNDS -68

bool sound_details(struct SoundDetails* details) {
    memset(details, 0, sizeof(*details));
    return system_call(CALL_SOUND, (uint64_t) details, sizeof(*details), 0) == 0;
}

int64_t sound_play(const struct SoundFrame* frames, size_t count) {
    return system_call(CALL_PLAY, (uint64_t) frames, count, true);
}

int64_t sound_play_now(const struct SoundFrame* frames, size_t count) {
    return system_call(CALL_PLAY, (uint64_t) frames, count, false);
}

void sound_forget() {
    system_call(CALL_CHANGE, CHANGE_FORGET, 0, 0);
}

const char* sound_problem(int64_t problem) {
    return problem == PROBLEM_NO_SOUND ? "no sound card was found"
        : problem == PROBLEM_TOO_MANY_SOUNDS ? "too many programs play something"
        : problem == PROBLEM_BAD_CALL ? "this needs a newer Folf-OS" : problem_name(problem);
}
