# Games

Games draw with text graphics, like many games for the C64 did: a grid of 80 x 25
characters in 16 colors, where the characters can get a new look.

```c
#include "game.h"

int main() {
    int x = 20;

    while (next_key() != KEY_ESCAPE) {
        x += is_key_down(KEY_RIGHT) - is_key_down(KEY_LEFT);
        draw_clear(BLUE);
        draw_text(x, 12, "<o>", YELLOW, BLUE);
        screen_show();
        sleep_ms(20);
    }
    return 0;
}
```

Put it in the `programs` folder, or in `programs/packages` to offer it as a
download (see [packages.md](packages.md)). [game.h](../programs/lib/game.h) lists
everything, and [snake.c](../programs/packages/snake.c) is a complete example.

| For | Use |
|---|---|
| Drawing | `draw_clear`, `draw_text`, `draw_number`, `draw_char`, then `screen_show` |
| Your own graphics | `make_tile` and `draw_tile`: squares of 16 x 16 pixels, 40 x 25 on the screen |
| Keys | `next_key` for each press, `is_key_down` for what is held |
| Sound | `beep`: one tone at a time. For more, see [sound.md](sound.md). |
| Chance | `random_number` |

Draw the whole picture each time. Nobody sees it until `screen_show`, so nothing
flickers.

The normal screen comes back when a game ends or crashes. Ctrl+C stops a game.
Ctrl+Z pauses it, and `fg` continues it.

## How it works

The video card has room for several text screens and sets of characters. A game
uses the second set, and two screens that take turns. The normal screen stays
where it is, so other programs can keep printing on it meanwhile.

| File | Job |
|---|---|
| `X86_64/vga.c` | The second screen and its characters |
| `X86_64/speaker.c` | Tones, from the [sound card](sound.md) or the PC speaker |
| `X86_64/keyboard.c` | Which keys are down |
| `kernel/game.c` | Gives these to the program in the foreground |
| `programs/lib/game.c` | The functions for games |

## Limits

- A tile has one color and a background, and things move by a whole character.
- Games can't use the mouse yet.
- Games need a Folf-OS with this screen. On an older one, Snake only says so.
