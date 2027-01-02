#include "account_call.h"
#include "app_screen.h"
#include "background.h"
#include "clipboard.h"
#include "clock.h"
#include "computer_call.h"
#include "cpu_state.h"
#include "desktop.h"
#include "firewall_call.h"
#include "disk_call.h"
#include "folder_call.h"
#include "game.h"
#include "labels.h"
#include "mouse_call.h"
#include "network_call.h"
#include "open_files.h"
#include "print.h"
#include "processors.h"
#include "program.h"
#include "program_call.h"
#include "screen_size.h"
#include "pixel_windows.h"
#include "services.h"
#include "socket_call.h"
#include "streams.h"
#include "string.h"
#include "sound_call.h"
#include "swap_call.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "web_call.h"

// What programs can ask the kernel to do. These numbers must match
// those in programs/lib, and must never change once programs use them.
enum SystemCall {
    CALL_EXIT = 0,
    CALL_PRINT = 1,
    CALL_READ_KEY = 2,
    CALL_FILE_OPEN = 3,
    CALL_FILE_CREATE = 4,
    CALL_FILE_READ = 5,
    CALL_FILE_WRITE = 6,
    CALL_FILE_CLOSE = 7,
    CALL_FILE_REMOVE = 8,
    CALL_TIME = 9,
    CALL_SLEEP = 10,
    CALL_MEMORY = 11,
    CALL_COLOR = 12,
    CALL_CLEAR = 13,
    CALL_PRINT_PROBLEM = 14,
    CALL_SHOW = 15,
    CALL_SET_CHARACTERS = 16,
    CALL_NEXT_KEY = 17,
    CALL_IS_KEY_DOWN = 18,
    CALL_BEEP = 19,
    CALL_SCREEN_SIZE = 20,
    CALL_SCREEN_SHOW = 21,
    CALL_ANY_KEY = 22,
    CALL_WEB_GET = 23,
    CALL_SCREEN_PIXELS = 24,
    CALL_CLICK = 25,
    CALL_BACKGROUND_SIZE = 26,
    CALL_BACKGROUND_SET = 27,
    CALL_FOLDER_NEXT = 28,
    CALL_FULL_PATH = 29,
    CALL_READ_INPUT = 30,
    CALL_MAKE_PIPE = 31,
    CALL_START = 32,
    CALL_WAIT = 33,
    CALL_STOP = 34,
    CALL_PRINT_ON_SCREEN = 35,
    CALL_CONNECTIONS = 36,
    CALL_IS_RUNNING = 37,
    CALL_CONNECT = 38,
    CALL_SERVE = 39,
    CALL_ACCEPT = 40,
    CALL_WAIT_FOR_ANY = 41,
    CALL_END_WRITING = 42,
    CALL_WHO = 43,
    CALL_SCREEN_SIZES = 44,
    CALL_SCREEN_CHOOSE = 45,
    CALL_ACCOUNTS = 46,
    CALL_ACCOUNT_CHANGE = 47,
    CALL_FOLDER_READ = 48,
    CALL_FOLDER_MAKE = 49,
    CALL_REMOVE = 50,
    CALL_RENAME = 51,
    CALL_DRIVE = 52,
    CALL_OPEN_WINDOW = 53,
    CALL_ASK_FOR = 54,
    CALL_COMPUTER = 55,
    CALL_PROGRAMS = 56,
    CALL_END_PROGRAM = 57,
    CALL_KEY_WITHIN = 58,
    CALL_DRIVE_FREE = 59,
    CALL_DISK = 60,
    CALL_DISK_CHANGE = 61,
    CALL_FILE_SIZE = 62,
    CALL_DISK_CHECK = 63,
    CALL_CLIPBOARD_PUT = 64,
    CALL_CLIPBOARD_GET = 65,
    CALL_NETWORK = 66,
    CALL_NETWORK_CHANGE = 67,
    CALL_NETWORK_CONNECT = 68,
    CALL_MOUSE = 69,
    CALL_WHO_EXACTLY = 70,
    CALL_DATE = 71,
    CALL_SERVICE = 72,
    CALL_SERVICE_CHANGE = 73,
    CALL_IS_STOP_WANTED = 74,
    CALL_PATH_DETAILS = 75,
    CALL_LINK = 76,
    CALL_PATH_CHANGE = 77,
    CALL_PIXELS_OPEN = 78,
    CALL_PIXELS_CHANGE = 79,
    CALL_PIXELS_SHOW = 80,
    CALL_PIXELS_EVENT = 81,
    CALL_WRITE_NOW = 82,
    CALL_FIREWALL = 83,
    CALL_FIREWALL_CHANGE = 84,
    CALL_SWAP = 85,
    CALL_SWAP_CHANGE = 86,
    CALL_SOUND = 87,
    CALL_SOUND_PLAY = 88,
    CALL_SOUND_CHANGE = 89,
};

// Let others run after this much work
#define BYTES_PER_TURN 16384

static int64_t print_problem(int64_t problem) {
    const char* text = problem_text(problem);

    if (tasks_current()->output == NULL) {
        print_str(text);
    } else {
        stream_write(tasks_current()->output, (const uint8_t*) text, strlen(text), true);
    }
    return 0;
}

static int64_t call_sleep(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start < time && !tasks_is_interrupted()) {
        timer_rest();
    }

    return 0;
}

static int64_t call_with_path(int64_t (*function)(const char*), uint64_t address) {
    char path[PATH_SIZE];

    return user_memory_copy_text(address, path, sizeof(path)) ? function(path) : PROBLEM_BAD_ADDRESS;
}

static int64_t call_open_window(uint64_t program_address, uint64_t file_address) {
    char program[PATH_SIZE];
    char file[PATH_SIZE];

    if (!user_memory_copy_text(program_address, program, sizeof(program))
        || !user_memory_copy_text(file_address, file, sizeof(file))) {
        return PROBLEM_BAD_ADDRESS;
    }
    return desktop_open_window(program, file) ? 0 : PROBLEM_NO_DESKTOP;
}

static int64_t call_read(uint64_t file, uint64_t address, uint64_t size) {
    uint64_t done = 0;

    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }

    struct Stream* pipe = open_files_get_pipe(file, false);
    if (pipe != NULL) {
        return problem_from_stream(stream_read(pipe, (uint8_t*) address, size, true));
    }

    while (true) {
        uint64_t length = size - done < BYTES_PER_TURN ? size - done : BYTES_PER_TURN;
        int64_t result = open_files_read(file, (uint8_t*) address + done, length);

        if (result < 0) {
            return result;
        }
        done += result;
        if ((uint64_t) result < length || done == size || tasks_current()->is_stop_wanted) {
            return done;
        }
        tasks_yield();
    }
}

static int64_t call_write(uint64_t file, uint64_t address, uint64_t size) {
    uint64_t done = 0;

    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    struct Stream* pipe = open_files_get_pipe(file, true);
    if (pipe != NULL) {
        return problem_from_stream(stream_write(pipe, (const uint8_t*) address, size, true));
    }

    while (true) {
        uint64_t length = size - done < BYTES_PER_TURN ? size - done : BYTES_PER_TURN;
        int64_t result = open_files_write(file, (const uint8_t*) address + done, length);

        if (result < 0) {
            return result;
        }
        done += result;
        if (done == size || tasks_current()->is_stop_wanted) {
            return done;
        }
        tasks_yield();
    }
}

// As much as fits now.
static int64_t call_write_now(uint64_t file, uint64_t address, uint64_t size) {
    struct Stream* pipe = open_files_get_pipe(file, true);

    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (pipe == NULL) {
        return PROBLEM_BAD_FILE;
    }
    int64_t result = stream_write(pipe, (const uint8_t*) address, size, false);
    return result == STREAM_MUST_WAIT ? 0 : problem_from_stream(result);
}

// A service has no window, and nobody has to be there to look at it. So it can't do anything
// to the screen, the keyboard or the clipboard.
static bool needs_person(uint64_t number) {
    switch (number) {
        case CALL_SHOW:
        case CALL_SET_CHARACTERS:
        case CALL_NEXT_KEY:
        case CALL_IS_KEY_DOWN:
        case CALL_BEEP:
        case CALL_SCREEN_SHOW:
        case CALL_ANY_KEY:
        case CALL_SCREEN_PIXELS:
        case CALL_CLICK:
        case CALL_BACKGROUND_SET:
        case CALL_SOUND_CHANGE:
        case CALL_SCREEN_CHOOSE:
        case CALL_OPEN_WINDOW:
        case CALL_ASK_FOR:
        case CALL_KEY_WITHIN:
        case CALL_CLIPBOARD_PUT:
        case CALL_CLIPBOARD_GET:
        case CALL_MOUSE:
        case CALL_PIXELS_OPEN:
        case CALL_PIXELS_CHANGE:
        case CALL_PIXELS_SHOW:
        case CALL_PIXELS_EVENT:
            return true;
        default:
            return false;
    }
}

// Once a program has asked this, it has to end itself when someone stops it. If that takes
// too long, it is stopped anyway.
static int64_t is_stop_wanted() {
    struct Task* program = tasks_program(tasks_current());

    __atomic_or_fetch(&program->signals_caught, SIGNAL_BIT(SIGNAL_TERMINATE), __ATOMIC_SEQ_CST);
    return ((tasks_current()->signals_waiting | program->signals_waiting | program->signals_for_any) & SIGNAL_BIT(SIGNAL_TERMINATE)) != 0;
}

static int64_t call_date(uint64_t address) {
    struct ClockDate date;

    if (!user_memory_check(address, sizeof(date), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    clock_to_date(clock_ms() / 1000, &date);
    memcpy((void*) address, &date, sizeof(date));
    return 0;
}

// Nothing from a program can be trusted. Every address is checked before use.
static int64_t run_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    if (tasks_current()->identity != NULL && needs_person(number)) {
        return -(int64_t) FAT_NOT_ALLOWED;
    }
    switch (number) {
        case CALL_EXIT:
            program_exit((int) a);
        case CALL_PRINT:
            return program_call_print(a, b);
        case CALL_READ_KEY:
            return program_call_read_key();
        case CALL_FILE_OPEN:
            return call_with_path(open_files_open, a);
        case CALL_FILE_CREATE:
            return call_with_path(open_files_create, a);
        case CALL_FILE_READ:
            return call_read(a, b, c);
        case CALL_FILE_WRITE:
            return call_write(a, b, c);
        case CALL_FILE_CLOSE:
            return open_files_close(a);
        case CALL_FILE_REMOVE:
            return call_with_path(open_files_remove, a);
        case CALL_TIME:
            return timer_ms();
        case CALL_SLEEP:
            return call_sleep(a);
        case CALL_MEMORY:
            return program_grow(a);
        case CALL_COLOR:
            print_set_color(a & 15, b & 15);
            return 0;
        case CALL_CLEAR:
            if (tasks_current()->output == NULL) {
                print_clear();
            }
            return 0;
        case CALL_PRINT_PROBLEM:
            return print_problem(a);
        case CALL_SHOW:
            return game_show(a);
        case CALL_SET_CHARACTERS:
            return game_set_characters(a, b, c);
        case CALL_NEXT_KEY:
            return game_next_key();
        case CALL_IS_KEY_DOWN:
            return game_is_key_down(a);
        case CALL_BEEP:
            return game_beep(a, b);
        case CALL_SCREEN_SIZE:
            return app_screen_size();
        case CALL_SCREEN_SHOW:
            return app_screen_show(a, b, c);
        case CALL_ANY_KEY:
            return app_screen_read_key();
        case CALL_WEB_GET:
            return web_call_get(a, b, c);
        case CALL_SCREEN_PIXELS:
            return app_screen_show_pixels(a, b, c);
        case CALL_CLICK:
            return app_screen_click();
        case CALL_BACKGROUND_SIZE:
            return background_size();
        case CALL_BACKGROUND_SET:
            return background_set(a, b, c);
        case CALL_FOLDER_NEXT:
            return folder_call_next(a, b);
        case CALL_FULL_PATH:
            return folder_call_full_path(a, b, c);
        case CALL_READ_INPUT:
            return program_call_read_input(a, b);
        case CALL_MAKE_PIPE:
            return program_call_make_pipe(a);
        case CALL_START:
            return program_call_start(a);
        case CALL_WAIT:
            return program_call_wait(a);
        case CALL_STOP:
            return program_call_stop(a);
        case CALL_PRINT_ON_SCREEN:
            return program_call_print_on_screen(a, b);
        case CALL_CONNECTIONS:
            return program_call_connections();
        case CALL_IS_RUNNING:
            return program_call_is_running(a);
        case CALL_CONNECT:
            return socket_call_connect(a, b);
        case CALL_SERVE:
            return socket_call_serve(a, b);
        case CALL_ACCEPT:
            return socket_call_accept(a);
        case CALL_WAIT_FOR_ANY:
            return socket_call_wait(a, b, c);
        case CALL_END_WRITING:
            return socket_call_end_writing(a);
        case CALL_WHO:
            return socket_call_who(a, b);
        case CALL_SCREEN_SIZES:
            return screen_size_call_list(a, b);
        case CALL_SCREEN_CHOOSE:
            return screen_size_call_choose(a, b);
        case CALL_ACCOUNTS:
            return account_call_list(a, b);
        case CALL_ACCOUNT_CHANGE:
            return account_call_change(a, b);
        case CALL_FOLDER_READ:
            return folder_call_read(a, b, c);
        case CALL_FOLDER_MAKE:
            return folder_call_make(a);
        case CALL_REMOVE:
            return folder_call_remove(a);
        case CALL_RENAME:
            return folder_call_rename(a, b);
        case CALL_DRIVE:
            return folder_call_drive(a, b);
        case CALL_OPEN_WINDOW:
            return call_open_window(a, b);
        case CALL_ASK_FOR:
            return app_screen_ask_for(a);
        case CALL_COMPUTER:
            return computer_call_details(a, b);
        case CALL_PROGRAMS:
            return computer_call_programs(a, b, c);
        case CALL_END_PROGRAM:
            return computer_call_end(a, b);
        case CALL_KEY_WITHIN:
            return app_screen_read_key_within(a);
        case CALL_DRIVE_FREE:
            return folder_call_free(a);
        case CALL_DISK:
            return disk_call_get(a, b, c);
        case CALL_DISK_CHANGE:
            return disk_call_change(a, b);
        case CALL_FILE_SIZE:
            return folder_call_size(a);
        case CALL_DISK_CHECK:
            return disk_call_check(a, b, c);
        case CALL_CLIPBOARD_PUT:
            return clipboard_call_put(a, b, c);
        case CALL_CLIPBOARD_GET:
            return clipboard_call_get(a, b, c);
        case CALL_NETWORK:
            return network_call_get(a, b);
        case CALL_NETWORK_CHANGE:
            return network_call_change(a, b);
        case CALL_NETWORK_CONNECT:
            return network_call_connect();
        case CALL_MOUSE:
            return mouse_call_change(a, b, c);
        case CALL_SERVICE:
            return service_call_get(a, b, c);
        case CALL_SERVICE_CHANGE:
            return service_call_do(a, b);
        case CALL_IS_STOP_WANTED:
            return is_stop_wanted();
        case CALL_PATH_DETAILS:
            return labels_call_details(a, b);
        case CALL_LINK:
            return labels_call_link(a, b, c);
        case CALL_PATH_CHANGE:
            return labels_call_change(a, b, c);
        case CALL_PIXELS_OPEN:
            return pixel_call_open(a);
        case CALL_PIXELS_CHANGE:
            return pixel_call_change(a, b, c);
        case CALL_PIXELS_SHOW:
            return pixel_call_show(a, b);
        case CALL_PIXELS_EVENT:
            return pixel_call_next_event(a);
        case CALL_WRITE_NOW:
            return call_write_now(a, b, c);
        case CALL_WHO_EXACTLY:
            return socket_call_who_exactly(a, b);
        case CALL_FIREWALL:
            return firewall_call_get(a, b);
        case CALL_FIREWALL_CHANGE:
            return firewall_call_change(a, b);
        case CALL_SWAP:
            return swap_call_get(a, b, c);
        case CALL_SWAP_CHANGE:
            return swap_call_change(a);
        case CALL_SOUND:
            return sound_call_get(a, b);
        case CALL_SOUND_PLAY:
            return sound_call_write(a, b, c);
        case CALL_SOUND_CHANGE:
            return sound_call_change(a, b);
        case CALL_DATE:
            return call_date(a);
        default:
            return PROBLEM_BAD_CALL;
    }
}

// Called by exceptions.asm when a program uses "int 0x80".
void system_call(struct CpuState* state) {
    __asm__ volatile ("sti"); // the keyboard and timer must keep working
    kernel_lock();

    // Linux programs have their own calls (see linux_calls.c)
    state->rax = tasks_current()->linux_program == NULL
        ? run_call(state->rax, state->rdi, state->rsi, state->rdx) : PROBLEM_BAD_CALL;
    tasks_wait_if_paused();
    if (tasks_current()->is_stop_wanted) {
        program_stop();
    }

    kernel_unlock();
}
