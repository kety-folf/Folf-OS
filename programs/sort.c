#include "start.h"

// Sort the lines of a file, or of what another program prints:
//   sort names.txt
//   ls | sort

#define START_SIZE 65536

static char* text;
static size_t length = 0;

// Read everything until the end. The memory grows in place, because each new part comes
// right after the last one.
static int64_t read_all(int file) {
    size_t room = START_SIZE;
    int64_t size;

    text = memory_grow(room);
    while (text != NULL) {
        size = file >= 0 ? file_read(file, text + length, room - length - 1) : read_input(text + length, room - length - 1);
        if (size <= 0) {
            return size;
        }
        length += size;
        if (room - length < 4096) {
            if (memory_grow(room) == NULL) {
                text = NULL;
            }
            room *= 2;
        }
    }

    print_on_screen("sort: not enough memory\n");
    exit(1);
}

// Put line numbers first to end - 1 in order, by sorting both halves and then taking the
// smaller one of their first lines again and again.
static void sort_lines(char** lines, char** spare, int64_t first, int64_t end) {
    int64_t middle = first + (end - first) / 2;
    int64_t left = first, right = middle;

    if (end - first < 2) {
        return;
    }
    sort_lines(lines, spare, first, middle);
    sort_lines(lines, spare, middle, end);
    for (int64_t i = first; i < end; i++) {
        bool is_left = left < middle && (right == end || strcmp(lines[left], lines[right]) <= 0);

        spare[i] = is_left ? lines[left++] : lines[right++];
    }
    memcpy(lines + first, spare + first, (end - first) * sizeof(char*));
}

int main(int argc, char** argv) {
    int file = argc > 1 ? file_open(argv[1]) : -1;
    int64_t count = 0;

    if (argc > 1 && file < 0) {
        print_problem(argv[1], file);
        return 1;
    }
    int64_t result = read_all(file);
    if (result < 0) {
        print_problem(argc > 1 ? argv[1] : "sort", result);
        return 1;
    }

    // each line becomes a text of its own
    for (size_t i = 0; i < length; i++) {
        count += text[i] == '\n' || i == length - 1;
    }
    if (count == 0) {
        return 0;
    }
    char** lines = memory_grow(2 * count * sizeof(char*));
    if (lines == NULL) {
        print_on_screen("sort: not enough memory\n");
        return 1;
    }
    char* start = text;
    for (int64_t i = 0; i < count; i++) {
        lines[i] = start;
        while (start < text + length && *start != '\n') {
            start++;
        }
        *start++ = '\0';
    }

    sort_lines(lines, lines + count, 0, count);
    for (int64_t i = 0; i < count; i++) {
        print(lines[i]);
        print("\n");
    }
    return 0;
}
