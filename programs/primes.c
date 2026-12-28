#include "folf.h"

// Count the prime numbers up to a number. Slow on purpose, to try running
// something else at the same time.
int main(int argc, char** argv) {
    int64_t last;
    int64_t count = 0;

    if (argc < 2 || !read_number(argv[1], &last)) {
        print("Usage: primes <up to>\n");
        return 1;
    }

    uint64_t start = time_ms();
    for (int64_t number = 2; number <= last; number++) {
        bool is_prime = true;

        for (int64_t i = 2; i * i <= number && is_prime; i++) {
            is_prime = number % i != 0;
        }
        count += is_prime;
    }

    print("There are ");
    print_number(count);
    print(" primes up to ");
    print_number(last);
    print(" (");
    print_number(time_ms() - start);
    print(" ms)\n");
    return 0;
}
