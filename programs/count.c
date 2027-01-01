#include "start.h"

// Count the lines, words and letters in a file, or in what another program prints, like
// "ls | count". With a second name, also save the result there.
int main(int argc, char** argv) {
    char data[4096];
    int64_t size;
    int64_t lines = 0, words = 0, letters = 0;
    bool in_word = false;

    if (argc < 2 && input_is_keyboard()) {
        print("Usage: count <file> [save to]\n");
        return 1;
    }

    int file = argc < 2 ? -1 : file_open(argv[1]);
    if (argc > 1 && file < 0) {
        print_problem(argv[1], file);
        return 1;
    }

    while ((size = file >= 0 ? file_read(file, data, sizeof(data)) : read_input(data, sizeof(data))) > 0) {
        for (int64_t i = 0; i < size; i++) {
            bool is_space = data[i] == ' ' || data[i] == '\n' || data[i] == '\t' || data[i] == '\r';

            lines += data[i] == '\n';
            words += !is_space && !in_word;
            in_word = !is_space;
        }
        letters += size;
    }
    if (file >= 0) {
        file_close(file);
    }
    if (size < 0) {
        print_problem(argc < 2 ? "count" : argv[1], size);
        return 1;
    }

    print_number(lines);
    print(" lines, ");
    print_number(words);
    print(" words, ");
    print_number(letters);
    print(" letters\n");

    if (argc > 2) {
        int output = file_create(argv[2]);
        if (output < 0) {
            print_problem(argv[2], output);
            return 1;
        }

        // one dot for each word, so big files make big results
        for (int64_t i = 0; i < words; i++) {
            file_write(output, ".", 1);
        }
        int result = file_close(output);
        if (result < 0) {
            print_problem(argv[2], result);
            return 1;
        }
        print("Saved\n");
    }

    return 0;
}
