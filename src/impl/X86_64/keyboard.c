#include "keyboard.h"
#include "cpu_state.h"
#include "interrupts.h"
#include "keyboard_map.h"
#include "port.h"
#include "program.h"

#include <stdbool.h>
#include <stddef.h>

#define KEYBOARD_IRQ 1
#define KEYBOARD_DATA 0x60
#define KEYBOARD_STATUS 0x64

#define KEY_RELEASED 0x80
#define KEY_EXTENDED 0xE0
#define KEY_CONTROL 0x1D
#define KEY_C 0x2E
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

static void (*idle_function)() = NULL;

static bool left_shift = false;
static bool right_shift = false;
static bool caps_lock = false;
static bool left_control = false;
static bool right_control = false;
static volatile bool is_stop_wanted = false;
static bool extended = false;

static void add_to_buffer(char character) {
    size_t next = (write_index + 1) % BUFFER_SIZE;

    // drop the key if the buffer is full
    if (next != read_index) {
        key_buffer[write_index] = character;
        write_index = next;
    }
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
            is_stop_wanted = true;
            add_to_buffer(KEY_STOP); // wakes up anything waiting for a key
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

__attribute__((interrupt))
static void keyboard_irq(struct InterruptFrame* frame) {
    handle_scancode(port_read(KEYBOARD_DATA));
    interrupts_end_irq(KEYBOARD_IRQ);

    // If the kernel is busy with a system call, that stops the program itself.
    if (is_stop_wanted && is_from_program(frame->cs)) {
        program_stop();
    }
}

void keyboard_init() {
    // Throw away keys pressed during boot: the keyboard sends no more
    // interrupts until old data has been read.
    for (int i = 0; i < 16 && (port_read(KEYBOARD_STATUS) & 1); i++) {
        port_read(KEYBOARD_DATA);
    }

    interrupts_set_irq_handler(KEYBOARD_IRQ, keyboard_irq);
}

bool keyboard_is_stop_wanted() {
    return is_stop_wanted;
}

void keyboard_clear_stop() {
    is_stop_wanted = false;
}

void keyboard_set_idle(void (*idle)()) {
    idle_function = idle;
}

char keyboard_read_char() {
    while (idle_function != NULL && read_index == write_index) {
        idle_function();
        __asm__ volatile ("hlt"); // the timer wakes this up every millisecond
    }

    // Interrupts are off while checking the buffer, so a key cannot arrive
    // between the check and the hlt. sti only takes effect after the next
    // instruction, so "sti; hlt" always wakes up for that key.
    __asm__ volatile ("cli");
    while (read_index == write_index) {
        __asm__ volatile ("sti; hlt; cli");
    }

    char character = key_buffer[read_index];
    read_index = (read_index + 1) % BUFFER_SIZE;
    __asm__ volatile ("sti");

    return character;
}
