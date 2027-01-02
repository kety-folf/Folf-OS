#include "keyboard.h"
#include "boot_info.h"
#include "console.h"
#include "interrupts.h"
#include "keyboard_map.h"
#include "mouse.h"
#include "port.h"
#include "power.h"
#include "program.h"
#include "tasks.h"
#include "timer.h"

#include <stdbool.h>
#include <stddef.h>

#define KEYBOARD_IRQ 1
#define MOUSE_IRQ 12
#define KEYBOARD_DATA 0x60
#define KEYBOARD_STATUS 0x64
#define STATUS_HAS_DATA (1 << 0)
#define STATUS_FROM_MOUSE (1 << 5)
#define STATUS_IS_BUSY (1 << 1)
#define STATUS_NOTHING 0xFF // there is no such controller

// For the controller
#define KEYBOARD_COMMAND 0x64
#define READ_SETTINGS 0x20
#define WRITE_SETTINGS 0x60
#define STOP_MOUSE 0xA7
#define STOP_KEYBOARD 0xAD
#define START_KEYBOARD 0xAE
#define SETTING_KEYBOARD_IRQ (1 << 0)
#define SETTING_KEYBOARD_OFF (1 << 4)
#define SETTING_TRANSLATE (1 << 6) // to the numbers that all PCs use

// For the keyboard
#define SEND_KEYS 0xF4
#define TRIES 50000 // reading a port takes about 1 microsecond

#define KEY_RELEASED 0x80
#define KEY_EXTENDED 0xE0
#define KEY_CONTROL 0x1D
#define KEY_C 0x2E
#define KEY_Z 0x2C
#define KEY_LEFT_SHIFT 0x2A
#define KEY_RIGHT_SHIFT 0x36
#define KEY_CAPS_LOCK 0x3A
#define KEY_ENTER 0x1C
#define KEY_SLASH 0x35
#define KEY_ALT 0x38
#define KEY_TAB 0x0F
#define KEY_F4 0x3E
#define KEY_F9 0x43
#define KEY_F10 0x44
#define KEY_ENTER 0x1C
#define MOST_STOP_KEYS 2 // that the program has not read yet
#define KEY_ESC 0x01
#define KEY_LEFT_LOGO 0x5B // these two are extended
#define KEY_RIGHT_LOGO 0x5C

static volatile bool is_down[256];

static void (*idle_function)() = NULL;

static bool left_shift = false;
static bool right_shift = false;
static volatile bool caps_lock = false;
static bool left_control = false;
static bool right_control = false;
static bool alt = false;
static bool extended = false;

// For the desktop: its own keys, or all of them
#define DESKTOP_KEYS 16
static volatile bool has_desktop = false;
static volatile bool is_all_for_desktop = false;
static volatile uint8_t desktop_keys[DESKTOP_KEYS];
static volatile size_t desktop_start = 0;
static volatile size_t desktop_end = 0;

// Each key as it goes down and up, for the programs of some windows
#define RAW_KEYS 64
static volatile bool is_raw_wanted = false;
static volatile struct RawKey raw_keys[RAW_KEYS];
static volatile size_t raw_start = 0;
static volatile size_t raw_end = 0;

// Keys come from interrupts of the first processor, and the desktop types on any of them.
static volatile bool is_adding = false;

static bool add_typed(char character) {
    bool is_added = false;

    while (__atomic_exchange_n(&is_adding, true, __ATOMIC_ACQUIRE)) {
        __asm__ volatile ("pause");
    }
    struct Console* console = console_focused();
    size_t next = console != NULL ? (console->typed_end + 1) % CONSOLE_KEYS : 0;

    // drop the key if the buffer is full
    if (console != NULL && next != console->typed_start) {
        console->typed[console->typed_end] = character;
        console->typed_end = next;
        is_added = true;
    }
    __atomic_store_n(&is_adding, false, __ATOMIC_RELEASE);
    return is_added;
}

bool keyboard_type(char character) {
    bool were_enabled = interrupts_disable();
    bool is_added = add_typed(character);

    if (were_enabled) {
        interrupts_enable();
    }
    return is_added;
}

static int get_game_key(uint8_t key, bool was_extended) {
    if (was_extended) {
        switch (key) {
            case 0x48: return KEY_UP;
            case 0x50: return KEY_DOWN;
            case 0x4B: return KEY_LEFT;
            case 0x4D: return KEY_RIGHT;
            case KEY_CONTROL: return KEY_CTRL;
            case KEY_ENTER: return '\n';
            case KEY_SLASH: return '/';
            default: return 0;
        }
    }

    switch (key) {
        case KEY_CONTROL: return KEY_CTRL;
        case KEY_LEFT_SHIFT:
        case KEY_RIGHT_SHIFT: return KEY_SHIFT;
        default: return keyboard_map[key];
    }
}

// Keys that type nothing, for programs that want them
static int get_extended_key(uint8_t key) {
    switch (key) {
        case 0x49: return KEY_PAGE_UP;
        case 0x51: return KEY_PAGE_DOWN;
        case 0x47: return KEY_HOME;
        case 0x4F: return KEY_END;
        case 0x53: return KEY_DELETE;
        default: return get_game_key(key, true);
    }
}

// Some programs use Ctrl+C for something else. But if one doesn't read its keys any more,
// it must still be possible to stop it.
static bool add_stop_key(struct Console* console, char key) {
    int unread = 0;

    for (size_t i = console->typed_start; i != console->typed_end; i = (i + 1) % CONSOLE_KEYS) {
        unread += console->typed[i] == key;
    }
    if (!console->foreground->wants_stop_keys || unread >= MOST_STOP_KEYS) {
        return false;
    }
    add_typed(key);
    return true;
}

// Ctrl and some signs also have a number on Linux.
static char get_control_key(char character) {
    switch (character) {
        case '[': return 27;
        case '\\': return 28;
        case ']': return 29;
        case '6': return 30;
        case '-':
        case '/': return 31;
        default: return character >= 'a' && character <= 'z' ? character - 'a' + 1 : 0;
    }
}

static bool is_all_wanted() {
    return console_focused() != NULL && console_focused()->foreground->wants_all_keys;
}

static void handle_game_key(int key, bool pressed) {
    struct Console* console = console_focused();

    if (key != 0 && pressed && !is_down[key] && console != NULL) {
        size_t next = (console->pressed_end + 1) % CONSOLE_KEYS;

        if (next != console->pressed_start) {
            console->pressed[console->pressed_end] = key;
            console->pressed_end = next;
        }
    }
    is_down[key] = pressed && key != 0;
}

static void add_desktop_key(uint8_t key) {
    size_t next = (desktop_end + 1) % DESKTOP_KEYS;

    if (key != 0 && next != desktop_start) {
        desktop_keys[desktop_end] = key;
        desktop_end = next;
    }
}

// True if nobody else may see this key.
static bool handle_desktop_key(uint8_t key, bool was_extended, bool pressed) {
    bool control = left_control || right_control;
    bool is_modifier = key == KEY_CONTROL || key == KEY_LEFT_SHIFT || key == KEY_RIGHT_SHIFT || key == KEY_ALT || key == KEY_CAPS_LOCK;

    if (!has_desktop || !pressed) {
        return false;
    }
    if (key == KEY_TAB && (alt || control)) {
        add_desktop_key(KEY_NEXT_WINDOW);
    } else if (key == KEY_F4 && alt) {
        add_desktop_key(KEY_CLOSE_WINDOW);
    } else if (key == KEY_ENTER && alt) {
        add_desktop_key(KEY_FULL_SCREEN);
    } else if (key == KEY_F10 && alt) {
        add_desktop_key(KEY_MAXIMIZE);
    } else if (key == KEY_F9 && alt) {
        add_desktop_key(KEY_MINIMIZE);
    } else if (key == KEY_ESC && control && (left_shift || right_shift)) {
        add_desktop_key(KEY_TASK_MANAGER);
    } else if ((key == KEY_ESC && control) || (was_extended && (key == KEY_LEFT_LOGO || key == KEY_RIGHT_LOGO))) {
        add_desktop_key(KEY_MENU);
    } else if (is_all_for_desktop && !is_modifier) {
        add_desktop_key(get_game_key(key, was_extended));
    } else {
        return false;
    }
    return true;
}

uint8_t keyboard_held() {
    return (left_shift || right_shift ? 1 : 0) | (caps_lock ? 2 : 0) | (left_control || right_control ? 4 : 0) | (alt ? 8 : 0);
}

static void add_raw_key(uint8_t key, bool was_extended, bool pressed) {
    size_t next = (raw_end + 1) % RAW_KEYS;

    if (next != raw_start) {
        raw_keys[raw_end].key = key | (was_extended ? RAW_EXTENDED : 0);
        raw_keys[raw_end].is_pressed = pressed;
        raw_keys[raw_end].held = keyboard_held();
        raw_end = next;
    }
}

void keyboard_keep_raw(bool is_wanted) {
    if (is_wanted && !is_raw_wanted) {
        raw_start = raw_end;
    }
    is_raw_wanted = is_wanted;
}

bool keyboard_next_raw(struct RawKey* key) {
    if (raw_start == raw_end) {
        return false;
    }
    key->key = raw_keys[raw_start].key;
    key->is_pressed = raw_keys[raw_start].is_pressed;
    key->held = raw_keys[raw_start].held;
    raw_start = (raw_start + 1) % RAW_KEYS;
    return true;
}

static bool is_crashing = false;

void keyboard_start_crash() {
    is_crashing = true;
}

void keyboard_handle_key(uint8_t key, bool was_extended, bool pressed) {
    if (is_crashing) {
        if (pressed) {
            power_reboot();
        }
        return;
    }
    if (handle_desktop_key(key, was_extended, pressed)) {
        return;
    }
    if (is_raw_wanted) {
        add_raw_key(key, was_extended, pressed);
    }
    handle_game_key(get_game_key(key, was_extended), pressed);

    if (key == KEY_ALT) {
        alt = pressed;
        return;
    }

    if (key == KEY_CONTROL) {
        if (was_extended) {
            right_control = pressed;
        } else {
            left_control = pressed;
        }
        return;
    }

    // Arrows, Delete, etc. share numbers with other keys. The only extended
    // keys that type something are Enter and / on the number pad.
    if (was_extended && key != KEY_ENTER && key != KEY_SLASH) {
        // keyboards also send a shift that nobody pressed, which is not one of these
        if (pressed && is_all_wanted() && get_extended_key(key) >= KEY_UP) {
            add_typed(get_extended_key(key));
        }
        return;
    }

    if (key == KEY_LEFT_SHIFT) {
        left_shift = pressed;
        return;
    }

    if (key == KEY_RIGHT_SHIFT) {
        right_shift = pressed;
        return;
    }

    if (!pressed) {
        return;
    }

    if (key == KEY_CAPS_LOCK) {
        caps_lock = !caps_lock;
        return;
    }

    if (left_control || right_control) {
        struct Console* console = console_focused();

        if (console == NULL) {
            return;
        }
        if ((key == KEY_C || key == KEY_Z) && console->foreground != console->owner && add_stop_key(console, get_control_key(keyboard_map[key]))) {
            return;
        }
        if (key == KEY_C) {
            // Ask only once: another processor can change it at any moment.
            struct Task* task = console->foreground;

            // the command line itself can't be stopped, but it can see the key
            if (task == console->owner) {
                add_typed(KEY_STOP);
                console->is_stop_pressed = true;
            } else {
                tasks_interrupt_group(task, SIGNAL_INTERRUPT);
            }
        } else if (key == KEY_Z) {
            struct Task* task = console->foreground;

            if (task != console->owner) {
                tasks_interrupt_group(task, SIGNAL_PAUSE_KEY);
            }
        } else if (console->foreground->wants_control_keys && get_control_key(keyboard_map[key]) != 0) {
            add_typed(get_control_key(keyboard_map[key])); // the same numbers as on Linux
        }
        return;
    }

    if (key == KEY_TAB && (left_shift || right_shift) && is_all_wanted()) {
        add_typed((char) KEY_BACK_TAB);
        return;
    }

    char character = keyboard_map[key];
    bool is_letter = character >= 'a' && character <= 'z';
    bool shift = (left_shift || right_shift) && !was_extended;

    // caps lock only changes letters, and shift undoes it
    if (is_letter ? shift != caps_lock : shift) {
        character = keyboard_map_shift[key];
    }

    if (character != 0) {
        if (alt && is_all_wanted() && console_focused()->foreground->wants_control_keys) {
            add_typed(27); // on Linux, Alt is the same as Escape before the key
        }
        add_typed(character);
    }
}

static void handle_scancode(uint8_t scancode) {
    bool was_extended = extended;

    extended = scancode == KEY_EXTENDED;
    if (!extended) {
        keyboard_handle_key(scancode & ~KEY_RELEASED, was_extended, !(scancode & KEY_RELEASED));
    }
}

// The keyboard and mouse share a controller, so either interrupt can find data
// from the other one.
static void read_controller() {
    if (mouse_is_answering()) {
        return;
    }
    for (int i = 0; i < 16; i++) {
        uint8_t status = port_read(KEYBOARD_STATUS);

        if (!(status & STATUS_HAS_DATA)) {
            return;
        }
        uint8_t data = port_read(KEYBOARD_DATA);
        if (status & STATUS_FROM_MOUSE) {
            mouse_handle_byte(data);
        } else {
            handle_scancode(data);
        }
    }
}

__attribute__((interrupt))
static void keyboard_irq(struct InterruptFrame* frame) {
    (void) frame;
    read_controller();
    interrupts_end_irq(KEYBOARD_IRQ);
}

__attribute__((interrupt))
static void mouse_irq(struct InterruptFrame* frame) {
    (void) frame;
    read_controller();
    interrupts_end_irq(MOUSE_IRQ);
}

static void send(uint16_t port, uint8_t value) {
    for (int i = 0; i < TRIES && (port_read(KEYBOARD_STATUS) & STATUS_IS_BUSY); i++) {
    }
    port_write(port, value);
}

static int receive() {
    for (int i = 0; i < TRIES; i++) {
        if (port_read(KEYBOARD_STATUS) & STATUS_HAS_DATA) {
            return port_read(KEYBOARD_DATA);
        }
    }
    return -1;
}

// A BIOS leaves the keyboard ready for us. UEFI doesn't have to.
static void prepare_controller() {
    send(KEYBOARD_COMMAND, STOP_KEYBOARD);
    send(KEYBOARD_COMMAND, STOP_MOUSE);
    keyboard_forget();
    send(KEYBOARD_COMMAND, READ_SETTINGS);
    int settings = receive();
    if (settings >= 0) {
        send(KEYBOARD_COMMAND, WRITE_SETTINGS);
        send(KEYBOARD_DATA, (settings | SETTING_KEYBOARD_IRQ | SETTING_TRANSLATE) & ~SETTING_KEYBOARD_OFF);
    }
    send(KEYBOARD_COMMAND, START_KEYBOARD);
    send(KEYBOARD_DATA, SEND_KEYS);
    receive(); // it says that this is fine
}

static volatile int num_others = 0;

static bool has_controller() {
    return port_read(KEYBOARD_STATUS) != STATUS_NOTHING;
}

void keyboard_count_others(int change) {
    num_others += change;
}

bool keyboard_exists() {
    return has_controller() || num_others > 0;
}

void keyboard_init() {
    if (boot_info_get_screen(NULL) && has_controller()) {
        prepare_controller();
    }
    keyboard_forget(); // pressed during boot
    interrupts_set_irq_handler(KEYBOARD_IRQ, keyboard_irq);
    interrupts_set_irq_handler(MOUSE_IRQ, mouse_irq);
}

void keyboard_forget() {
    for (int i = 0; i < 16 && (port_read(KEYBOARD_STATUS) & STATUS_HAS_DATA); i++) {
        port_read(KEYBOARD_DATA);
    }
}

bool keyboard_take_stop_key() {
    struct Console* console = console_current();
    bool was_pressed = __atomic_exchange_n(&console->is_stop_pressed, false, __ATOMIC_SEQ_CST);

    if (was_pressed) {
        console->typed_start = console->typed_end;
    }
    return was_pressed || console->is_closing;
}

int keyboard_next_key() {
    struct Console* console = console_current();

    console->typed_start = console->typed_end;
    if (console->pressed_start == console->pressed_end) {
        return 0;
    }

    int key = console->pressed[console->pressed_start];
    console->pressed_start = (console->pressed_start + 1) % CONSOLE_KEYS;
    return key;
}

bool keyboard_is_down(int key) {
    return is_down[key] && console_current() == console_focused();
}

void keyboard_forget_typed() {
    struct Console* console = console_current();

    console->typed_start = console->typed_end;
    console->pressed_start = console->pressed_end;
}

void keyboard_set_desktop(bool is_running, bool wants_all) {
    if (!is_running) {
        desktop_start = desktop_end;
    }
    is_all_for_desktop = wants_all;
    has_desktop = is_running;
}

int keyboard_next_desktop_key() {
    if (desktop_start == desktop_end) {
        return 0;
    }

    int key = desktop_keys[desktop_start];
    desktop_start = (desktop_start + 1) % DESKTOP_KEYS;
    return key;
}

void keyboard_set_idle(void (*idle)()) {
    idle_function = idle;
}

bool keyboard_is_caps_lock_on() {
    return caps_lock;
}

bool keyboard_has_typed() {
    return console_current()->typed_start != console_current()->typed_end;
}

char keyboard_read_char() {
    struct Task* task = tasks_current();
    struct Console* console = console_current();
    bool is_owner = task == console->owner;

    if (console == console_background()) {
        return KEY_END_OF_INPUT; // nobody can type there
    }

    while (1) {
        if (tasks_is_interrupted() || ((is_owner || task->own_console != NULL) && console->is_closing)) {
            return KEY_STOP;
        }
        // whoever reads in a group also decides which keys there are
        program_take_foreground();
        if ((console->foreground == task || task->own_console != NULL) && keyboard_has_typed()) {
            break;
        }
        if (idle_function != NULL && is_owner) {
            idle_function();
        }
        timer_rest();
    }

    char character = console->typed[console->typed_start];
    console->typed_start = (console->typed_start + 1) % CONSOLE_KEYS;
    return character;
}
