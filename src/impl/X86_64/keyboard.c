#include "keyboard.h"
#include "interrupts.h"
#include "keyboard_map.h"
#include "mouse.h"
#include "port.h"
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

// Characters typed but not read yet. The interrupt handler only moves
// write_index and keyboard_read_char only moves read_index.
#define BUFFER_SIZE 128
static volatile char key_buffer[BUFFER_SIZE];
static volatile size_t read_index = 0;
static volatile size_t write_index = 0;

// The same keys for games, without repeating when held
static volatile uint8_t pressed_keys[BUFFER_SIZE];
static volatile size_t pressed_read = 0;
static volatile size_t pressed_write = 0;
static volatile bool is_down[256];

static void (*idle_function)() = NULL;

static bool left_shift = false;
static bool right_shift = false;
static bool caps_lock = false;
static bool left_control = false;
static bool right_control = false;
static volatile bool is_background_wanted = false;
static volatile bool is_stop_pressed = false;
static bool extended = false;

static void add_to_buffer(char character) {
    size_t next = (write_index + 1) % BUFFER_SIZE;

    // drop the key if the buffer is full
    if (next != read_index) {
        key_buffer[write_index] = character;
        write_index = next;
    }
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

static void handle_game_key(int key, bool pressed) {
    size_t next = (pressed_write + 1) % BUFFER_SIZE;

    if (key != 0 && pressed && !is_down[key] && next != pressed_read) {
        pressed_keys[pressed_write] = key;
        pressed_write = next;
    }
    is_down[key] = pressed && key != 0;
}

static void handle_scancode(uint8_t scancode) {
    if (scancode == KEY_EXTENDED) {
        extended = true;
        return;
    }

    bool was_extended = extended;
    extended = false;

    bool pressed = !(scancode & KEY_RELEASED);
    uint8_t key = scancode & ~KEY_RELEASED;

    handle_game_key(get_game_key(key, was_extended), pressed);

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
        if (key == KEY_C) {
            // Ask only once: another processor can change it at any moment.
            struct Task* task = tasks_foreground();

            // the shell itself can't be stopped, but it can see the key
            if (task == tasks_get(0)) {
                add_to_buffer(KEY_STOP);
                is_stop_pressed = true;
            } else {
                task->is_stop_wanted = true;
            }
        } else if (key == KEY_Z) {
            is_background_wanted = true;
        }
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
        add_to_buffer(character);
    }
}

// The keyboard and mouse share a controller, so either interrupt can find data
// from the other one.
static void read_controller() {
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

void keyboard_init() {
    keyboard_forget(); // pressed during boot
    interrupts_set_irq_handler(KEYBOARD_IRQ, keyboard_irq);
    interrupts_set_irq_handler(MOUSE_IRQ, mouse_irq);
}

void keyboard_forget() {
    for (int i = 0; i < 16 && (port_read(KEYBOARD_STATUS) & STATUS_HAS_DATA); i++) {
        port_read(KEYBOARD_DATA);
    }
}

bool keyboard_take_background_key() {
    // in one step, so that a key pressed right now isn't lost
    return __atomic_exchange_n(&is_background_wanted, false, __ATOMIC_SEQ_CST);
}

bool keyboard_take_stop_key() {
    bool was_pressed = __atomic_exchange_n(&is_stop_pressed, false, __ATOMIC_SEQ_CST);

    if (was_pressed) {
        read_index = write_index;
    }
    return was_pressed;
}

int keyboard_next_key() {
    read_index = write_index;
    if (pressed_read == pressed_write) {
        return 0;
    }

    int key = pressed_keys[pressed_read];
    pressed_read = (pressed_read + 1) % BUFFER_SIZE;
    return key;
}

bool keyboard_is_down(int key) {
    return is_down[key];
}

void keyboard_forget_typed() {
    read_index = write_index;
    pressed_read = pressed_write;
}

void keyboard_set_idle(void (*idle)()) {
    idle_function = idle;
}

char keyboard_read_char() {
    struct Task* task = tasks_current();

    while (tasks_foreground() != task || read_index == write_index) {
        if (task->is_stop_wanted) {
            return KEY_STOP;
        }
        if (idle_function != NULL && task == tasks_get(0)) {
            idle_function();
        }
        timer_rest();
    }

    char character = key_buffer[read_index];
    read_index = (read_index + 1) % BUFFER_SIZE;
    return character;
}
