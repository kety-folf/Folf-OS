#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Everything a Folf-OS program can use. Write a main function like this:
//
//   int main(int argc, char** argv) {
//       print("Hello!\n");
//       return 0; // anything else means there was a problem
//   }
//
// Results below 0 are problems. Show one with print_problem().

// ---- Screen and keyboard ----

enum Color {
    BLACK, BLUE, GREEN, CYAN, RED, MAGENTA, BROWN, LIGHT_GRAY,
    DARK_GRAY, LIGHT_BLUE, LIGHT_GREEN, LIGHT_CYAN, LIGHT_RED, PINK, YELLOW, WHITE,
};

void print(const char* text);
void print_char(char character);
void print_number(int64_t number);
void print_problem(const char* name, int64_t problem);
void set_color(enum Color text, enum Color background);
void clear_screen();

// Wait for a key.
char read_key();

// Read a line, showing it as it is typed. Size includes the zero at the end.
void read_line(char* line, size_t size);

// ---- Files ----
// A new file only exists once it is closed.

int file_open(const char* path);
int file_create(const char* path);
int64_t file_read(int file, void* data, size_t size); // 0 at the end
int64_t file_write(int file, const void* data, size_t size);
int file_close(int file);
int file_remove(const char* path);

// ---- Everything else ----

__attribute__((noreturn)) void exit(int code);

// Milliseconds since the computer started.
uint64_t time_ms();
void sleep_ms(uint64_t time);

// Get more memory, or NULL if there is none. It is given back when the program
// ends. Each call uses at least 4 KB, so ask for a lot at once.
void* memory_grow(size_t size);

size_t strlen(const char* text);
int strcmp(const char* a, const char* b);
void* memcpy(void* to, const void* from, size_t size);
void* memmove(void* to, const void* from, size_t size);
void* memset(void* to, int value, size_t size);
int memcmp(const void* a, const void* b, size_t size);

// Turn text into a number. False if it isn't one.
bool read_number(const char* text, int64_t* number);

// Ask the kernel directly. The functions above are easier.
int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c);
