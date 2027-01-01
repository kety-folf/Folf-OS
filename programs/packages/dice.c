#include "folf.h"

// Roll dice: dice 3
int main(int argc, char** argv) {
    int64_t count = 1;
    int64_t total = 0;
    uint64_t random = time_ms() + 1;

    if (argc > 2 || (argc == 2 && (!read_number(argv[1], &count) || count < 1 || count > 20))) {
        print("Usage: dice [how many, up to 20]\n");
        return 1;
    }

    for (int64_t i = 0; i < count; i++) {
        random = random * 6364136223846793005 + 1442695040888963407;
        int64_t roll = (random >> 33) % 6 + 1;

        total += roll;
        print_number(roll);
        print_char(' ');
    }
    if (count > 1) {
        print("= ");
        print_number(total);
    }
    print_char('\n');
    return 0;
}
