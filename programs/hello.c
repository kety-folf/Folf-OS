#include "folf.h"

int main(int argc, char** argv) {
    set_color(LIGHT_CYAN, BLACK);
    print("Hello, ");
    print(argc > 1 ? argv[1] : "world");
    print("!\n");
    set_color(WHITE, BLACK);
    print("This is a real program, running in user mode.\n");
    return 0;
}
