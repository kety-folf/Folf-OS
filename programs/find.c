#include "start.h"

// Show only the lines that contain a text. Small and big letters are the same.
//   find milk shopping.txt
//   ls | find txt

#define LINE_SIZE 1024

static char small(char character) {
    return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

static bool contains(const char* line, const char* text) {
    for (; *line != '\0'; line++) {
        size_t i = 0;

        while (text[i] != '\0' && small(line[i]) == small(text[i])) {
            i++;
        }
        if (text[i] == '\0') {
            return true;
        }
    }

    return text[0] == '\0';
}

int main(int argc, char** argv) {
    static char data[4096];
    static char line[LINE_SIZE + 2];
    size_t length = 0;
    int64_t size;

    if (argc < 2) {
        print("Usage: find <text> [file]\n");
        return 1;
    }
    int file = argc > 2 ? file_open(argv[2]) : -1;
    if (argc > 2 && file < 0) {
        print_problem(argv[2], file);
        return 1;
    }

    while ((size = file >= 0 ? file_read(file, data, sizeof(data)) : read_input(data, sizeof(data))) > 0) {
        for (int64_t i = 0; i < size; i++) {
            bool is_end = data[i] == '\n';

            if (!is_end) {
                line[length++] = data[i];
            }
            if (is_end || length == LINE_SIZE) {
                line[length] = '\0';
                if (contains(line, argv[1])) {
                    print(line);
                    print("\n");
                }
                length = 0;
            }
        }
    }
    line[length] = '\0';
    if (length > 0 && contains(line, argv[1])) {
        print(line);
        print("\n");
    }
    if (size < 0) {
        print_problem(argc > 2 ? argv[2] : "find", size);
        return 1;
    }
    return 0;
}
