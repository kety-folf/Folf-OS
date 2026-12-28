#include "folf.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

int main(int argc, char** argv);

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    int64_t result;
    __asm__ volatile ("int $0x80" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c) : "memory");
    return result;
}

// The kernel starts programs here.
void _start(int argc, char** argv) {
    exit(main(argc, argv));
}

void exit(int code) {
    while (1) {
        system_call(0, code, 0, 0);
    }
}

void print(const char* text) {
    system_call(1, (uint64_t) text, strlen(text), 0);
}

void print_char(char character) {
    system_call(1, (uint64_t) &character, 1, 0);
}

void print_number(int64_t number) {
    char digits[21];
    size_t position = sizeof(digits);
    uint64_t left = number < 0 ? -(uint64_t) number : (uint64_t) number;

    digits[--position] = '\0';
    do {
        digits[--position] = '0' + left % 10;
        left /= 10;
    } while (left > 0);
    if (number < 0) {
        print_char('-');
    }
    print(digits + position);
}

void print_problem(const char* name, int64_t problem) {
    set_color(LIGHT_RED, BLACK);
    print(name);
    print(": ");
    system_call(14, problem, 0, 0);
    print("\n");
    set_color(WHITE, BLACK);
}

void set_color(enum Color text, enum Color background) {
    system_call(12, text, background, 0);
}

void clear_screen() {
    system_call(13, 0, 0, 0);
}

char read_key() {
    return system_call(2, 0, 0, 0);
}

void read_line(char* line, size_t size) {
    size_t length = 0;

    while (1) {
        char key = read_key();

        if (key == '\n') {
            print("\n");
            line[length] = '\0';
            return;
        }

        if (key == '\b') {
            if (length > 0) {
                print("\b");
                length--;
            }
        } else if (key >= ' ' && length + 1 < size) {
            print_char(key);
            line[length++] = key;
        }
    }
}

int file_open(const char* path) {
    return system_call(3, (uint64_t) path, 0, 0);
}

int file_create(const char* path) {
    return system_call(4, (uint64_t) path, 0, 0);
}

int64_t file_read(int file, void* data, size_t size) {
    return system_call(5, file, (uint64_t) data, size);
}

int64_t file_write(int file, const void* data, size_t size) {
    return system_call(6, file, (uint64_t) data, size);
}

int file_close(int file) {
    return system_call(7, file, 0, 0);
}

int file_remove(const char* path) {
    return system_call(8, (uint64_t) path, 0, 0);
}

uint64_t time_ms() {
    return system_call(9, 0, 0, 0);
}

void sleep_ms(uint64_t time) {
    system_call(10, time, 0, 0);
}

void* memory_grow(size_t size) {
    return (void*) system_call(11, size, 0, 0);
}

size_t strlen(const char* text) {
    const char* end = text;

    while (*end != '\0') {
        end++;
    }

    return end - text;
}

int strcmp(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }

    return (uint8_t) *a - (uint8_t) *b;
}

void* memcpy(void* to, const void* from, size_t size) {
    void* result = to;
    __asm__ volatile ("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
    return result;
}

void* memmove(void* to, const void* from, size_t size) {
    if ((uintptr_t) to <= (uintptr_t) from) {
        return memcpy(to, from, size);
    }

    volatile uint8_t* t = to;
    const uint8_t* f = from;
    while (size > 0) {
        size--;
        t[size] = f[size];
    }
    return to;
}

void* memset(void* to, int value, size_t size) {
    void* result = to;
    __asm__ volatile ("rep stosb" : "+D"(to), "+c"(size) : "a"(value) : "memory");
    return result;
}

int memcmp(const void* a, const void* b, size_t size) {
    const uint8_t* x = a;
    const uint8_t* y = b;

    for (size_t i = 0; i < size; i++) {
        if (x[i] != y[i]) {
            return x[i] - y[i];
        }
    }

    return 0;
}

bool read_number(const char* text, int64_t* number) {
    bool is_negative = *text == '-';
    uint64_t value = 0;

    text += is_negative;
    if (*text == '\0') {
        return false;
    }
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9' || value > (INT64_MAX - 9) / 10) {
            return false;
        }
        value = value * 10 + (*text - '0');
    }

    *number = is_negative ? -(int64_t) value : (int64_t) value;
    return true;
}
