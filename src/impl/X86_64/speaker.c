#include "speaker.h"
#include "port.h"
#include "sound.h"
#include "timer.h"

#define TIMER_DATA 0x42 // channel 2 is connected to the speaker
#define TIMER_COMMAND 0x43
#define TIMER_FREQUENCY 1193182
#define SPEAKER 0x61
#define SPEAKER_ON 3

static volatile uint64_t end = 0; // 0 is never

void speaker_play(uint32_t frequency, uint32_t milliseconds) {
    uint32_t divider = TIMER_FREQUENCY / frequency;

    if (sound_beep(frequency, milliseconds)) {
        return;
    }
    end = 0; // speaker_tick must not stop the new one
    port_write(TIMER_COMMAND, 0xB6);
    port_write(TIMER_DATA, divider & 0xFF);
    port_write(TIMER_DATA, divider >> 8);
    port_write(SPEAKER, port_read(SPEAKER) | SPEAKER_ON);
    end = timer_ms() + milliseconds;
}

void speaker_stop() {
    end = 0;
    sound_stop_beep();
    port_write(SPEAKER, port_read(SPEAKER) & ~SPEAKER_ON);
}

void speaker_tick() {
    if (end != 0 && timer_ms() >= end) {
        speaker_stop();
    }
}
