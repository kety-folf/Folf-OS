#include "connect.h"
#include "start.h"

// Chat with someone: one starts "chat", and the other one "chat" with the address of
// that computer. Both can also be windows on the same computer, with "localhost".

#define PORT 4000
#define LINE_SIZE 200

static int find_friend(int argc, char** argv) {
    if (argc > 1) {
        return connect_to(argv[1], PORT);
    }

    int server = server_open(PORT);
    if (server < 0) {
        return server;
    }
    print("Waiting for someone to connect. Ctrl+C stops.\n");
    int friend = server_accept(server);
    file_close(server); // one is enough
    return friend;
}

// What others send could be anything, so only show normal letters.
static void show(const char* text, int64_t length) {
    for (int64_t i = 0; i < length; i++) {
        if (text[i] == '\n' || (text[i] >= ' ' && text[i] < 127)) {
            print_char(text[i]);
        }
    }
}

int main(int argc, char** argv) {
    char line[LINE_SIZE];
    int friend = find_friend(argc, argv);

    if (friend < 0) {
        print_problem("chat", friend);
        return 1;
    }
    print("Connected. Type something and press Enter. An empty line stops.\n");

    while (true) {
        const int files[] = { friend, MY_INPUT };

        if (wait_for_any(files, 2, WAIT_FOREVER) == 0) {
            int64_t length = file_read(friend, line, sizeof(line));
            if (length <= 0) {
                print("They have left.\n");
                break;
            }
            set_color(LIGHT_CYAN, BLACK);
            show(line, length);
            set_color(WHITE, BLACK);
        } else {
            int64_t length = read_input(line, sizeof(line));
            if (length <= 1) {
                break; // only Enter, or the end
            }
            if (file_write(friend, line, length) < 0) {
                break;
            }
        }
    }

    file_close(friend);
    return 0;
}
