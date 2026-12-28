#include "folf.h"

// Guess the number.
int main() {
    int64_t secret = time_ms() * 7919 % 100 + 1;
    char line[16];

    print("I'm thinking of a number from 1 to 100.\n");
    for (int guesses = 1; ; guesses++) {
        int64_t guess;

        print("Your guess: ");
        read_line(line, sizeof(line));
        if (!read_number(line, &guess)) {
            print("That isn't a number.\n");
            guesses--;
        } else if (guess < secret) {
            print("Higher!\n");
        } else if (guess > secret) {
            print("Lower!\n");
        } else {
            set_color(LIGHT_GREEN, BLACK);
            print("Yes! Guesses: ");
            print_number(guesses);
            print("\n");
            return 0;
        }
    }
}
