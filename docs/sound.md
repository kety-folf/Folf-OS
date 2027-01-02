# Sound

Folf-OS plays sound with Intel HD Audio, which nearly every PC since 2005 has. Chips of Realtek,
Conexant, IDT, VIA and others work the same way. Type `pcinfo` to see whether yours was found.

| Command | |
|---|---|
| `play song.wav` | Play a WAV file. In the [file explorer](files.md) or on the desktop, open it. |
| `play song.wav &` | The same in the background. `stop` ends it. |
| `volume` | Show the volume |
| `volume 50` | Change it, from 0 to 100 |
| `volume off`, `volume on` | Switch all sound off and on |

In the window of `play`, Space pauses, S starts again, + and - change the volume, and Esc closes it.

[Settings](settings.md) has a page for the volume too, with a test tone. Everyone has their own
volume. It is in `settings.txt` in their home folder.

Up to 8 programs can play something at the same time. The tones of [games](games.md) also come from
the sound card, and only without one from the PC speaker.

## In your own programs

[sound.h](../programs/lib/sound.h) plays 48000 frames a second. Each has a number for the left and one
for the right. This needs Folf-OS 4.0 or newer.

```c
#include "sound.h"

int main() {
    static struct SoundFrame frames[SOUND_RATE]; // one second

    for (int i = 0; i < SOUND_RATE; i++) {
        frames[i].left = i / 50 % 2 == 0 ? 8000 : -8000; // 480 Hz
        frames[i].right = frames[i].left;
    }

    int64_t result = sound_play(frames, SOUND_RATE);
    if (result < 0) {
        print(sound_problem(result));
    }
    return 0;
}
```

`sound_play` waits while there is no room, and about a third of a second fits. A program that has
more to do uses `sound_play_now`, which never waits. What was given is still played after the program
ends, but not if someone stops it. [wave.h](../programs/lib/wave.h) reads WAV files.

## How it works

The card plays a round buffer in memory again and again. 1000 times a second, the clock adds up what
all programs want to play, and writes it 40 ms ahead of the card. So nothing else has to be on time.

The chip behind the card has many small parts, and each computer connects them in another way. Folf-OS
looks at every socket and speaker, and finds a way from there to a part that turns numbers into sound.
Then all of them play the same. The speakers of a laptop are quiet while headphones are plugged in.

| File | Job |
|---|---|
| `X86_64/hda.c` | The card, and whether headphones are plugged in |
| `kernel/hda_codec.c` | Finds the way through the chip |
| `kernel/sound.c` | Adds up the sound of all programs |
| `kernel/sound_call.c` | The calls for programs |
| `programs/lib/sound.c`, `sound_options.c` | The same for programs, and the volume of each person |
| `programs/lib/wave.c` | Reads WAV files, and changes their rate |
| `programs/built_in/play.c`, `volume.c` | The two programs |

## Limits

- Only WAV files that aren't packed: 8, 16, 24 or 32 bits, with any rate. No MP3 yet.
- No sound over HDMI or DisplayPort, USB or Bluetooth, and no microphone.
- Linux programs have no sound yet.
- Some laptops need a special trick for their speakers. Headphones usually work on those.
