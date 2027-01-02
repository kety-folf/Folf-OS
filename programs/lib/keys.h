#pragma once

// Keys that don't type a character. The rest are just their character.
enum Key {
    KEY_ESCAPE = 27,
    KEY_UP = 128,
    KEY_DOWN = 129,
    KEY_LEFT = 130,
    KEY_RIGHT = 131,
    KEY_SHIFT = 132, // these two only in games
    KEY_CTRL = 133,
    KEY_PAGE_UP = 140, // and these only from read_any_key
    KEY_PAGE_DOWN = 141,
    KEY_HOME = 142,
    KEY_END = 143,
    KEY_DELETE = 144,
    KEY_BACK_TAB = 145, // Shift+Tab
    KEY_CLICK = 147, // the mouse. window.h turns these into other keys.
    KEY_CHANGED = 146, // not a key: show everything again, maybe in another size
    KEY_WHEEL_UP = 149, // these only for programs that ask for them (see clipboard.h)
    KEY_WHEEL_DOWN = 150,
    KEY_HELD = 151, // the mouse moved with its button down
    KEY_DROP = 152, // files were dropped here
    KEY_LET_GO = 154, // the button, and nothing was dragged
    KEY_ASK_CLOSE = 153, // someone wants to close the window
};
