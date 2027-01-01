// A normal Linux program, which also runs on Folf-OS. See docs/linux.md.
//
//   gcc -O2 -static-pie hello.c -o hello

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(int argc, char** argv) {
    char name[64] = "";
    time_t now = time(NULL);

    printf("Hello from %s, with %d argument%s!\n", argv[0], argc - 1, argc == 2 ? "" : "s");
    printf("It is %s", asctime(gmtime(&now)));
    printf("One third is %.6f\n", 1.0 / 3.0);

    printf("What is your name? ");
    if (fgets(name, sizeof(name), stdin) == NULL) {
        return 1;
    }
    name[strcspn(name, "\n")] = '\0';

    // add a line to a file, and show all of it
    FILE* file = fopen("guests.txt", "a+");
    if (file == NULL) {
        perror("guests.txt");
        return 1;
    }
    fprintf(file, "%s\n", name);
    rewind(file);
    printf("Everyone who was here:\n");
    for (int c; (c = fgetc(file)) != EOF;) {
        putchar(c);
    }
    return fclose(file) == 0 ? 0 : 1;
}
