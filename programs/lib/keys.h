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
};
