#include "folf.h"

// Tell you when some seconds have passed. Best in the background: timer 60 &
int main(int argc, char** argv) {
    int64_t seconds;

    if (argc < 2 || !read_number(argv[1], &seconds) || seconds < 0) {
        print("Usage: timer <seconds> &\n");
        return 1;
    }

    sleep_ms(seconds * 1000);
    set_color(LIGHT_GREEN, BLACK);
    print("Time's up! That was ");
    print_number(seconds);
    print(" seconds.\n");
    return 0;
}
