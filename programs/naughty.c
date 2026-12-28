#include "folf.h"

// Tries to break the rules, to check that Folf-OS stops it.

#define KERNEL 0x100000
#define NOT_ALLOWED -11 // FAT_NOT_ALLOWED in src/intf/fat.h

static int use_all_stack(volatile int depth) {
    volatile char space[1000];
    space[depth % 1000] = depth;
    return use_all_stack(depth + 1) + space[0];
}

static int problems = 0;

static void must_fail(const char* name, int64_t result) {
    if (result >= 0) {
        set_color(LIGHT_RED, BLACK);
        print("NOT STOPPED: ");
        print(name);
        print("\n");
        set_color(WHITE, BLACK);
        problems++;
    }
}

// Ask the kernel for things that it must refuse.
static int try_bad_calls() {
    static const char constant[] = "read only";
    uint64_t end = 0x807FFFF000; // the end of our stack
    char byte = 'x';

    must_fail("unknown call", system_call(99, 0, 0, 0));
    must_fail("huge call number", system_call(-1, 0, 0, 0));
    must_fail("print kernel memory", system_call(1, KERNEL, 10, 0));
    must_fail("print NULL", system_call(1, 0, 10, 0));
    must_fail("print past our memory", system_call(1, end - 4, 8, 0));
    must_fail("print a size that wraps around", system_call(1, (uint64_t) &byte, -1, 0));
    must_fail("print between our parts", system_call(1, 0x8008000000, 1, 0));
    must_fail("open a path in the kernel", system_call(3, KERNEL, 0, 0));
    must_fail("open a path with no end", system_call(3, end - 1, 0, 0));

    // "programs/hello" is next to us, unless we were moved
    int file = file_open("/programs/hello");
    if (file < 0) {
        print("(can't find /programs/hello, so skipping some)\n");
    } else {
        must_fail("read into the kernel", system_call(5, file, KERNEL, 100));
        must_fail("read into a constant", system_call(5, file, (uint64_t) constant, 5));
        must_fail("read into our code", system_call(5, file, (uint64_t) try_bad_calls, 5));
        must_fail("write to a file open for reading", file_write(file, "a", 1));
        must_fail("remove an open file", file_remove("/programs/hello"));
        must_fail("read with a bad file number", file_read(8, &byte, 1));
        must_fail("read with a negative file number", file_read(-1, &byte, 1));
        must_fail("make a file that exists", file_create("/programs/hello"));
        file_close(file);
        must_fail("read a closed file", file_read(file, &byte, 1));
        must_fail("close it twice", file_close(file));

        int count = 0;
        while (file_open("/programs/hello") >= 0) {
            count++;
        }
        if (count != 8) {
            must_fail("open the right number of files", 0);
        }
    }

    must_fail("too much memory", memory_grow(1ull << 40) == NULL ? -1 : 0);
    must_fail("memory size that wraps around", memory_grow(-1) == NULL ? -1 : 0);
    print(problems == 0 ? "Everything was refused\n" : "Some things were NOT refused\n");
    return problems;
}

// Use files that only an admin may. This does nothing for an admin.
static int try_files() {
    static const char* const hidden[] = {
        "/boot/kernel.bin", "/BOOT/KERNEL.BIN", "/boot", "/boot/disk.id", "/boot/accounts.a", "/boot/accounts.b",
        "/programs/../boot/disk.id", "/./boot//disk.id",
    };
    int file = file_create("/evil.txt");

    if (file >= 0) {
        file_close(file);
        file_remove("/evil.txt");
        print("You are an admin, so this is allowed. Try it as a normal user.\n");
        return 0;
    }

    for (size_t i = 0; i < sizeof(hidden) / sizeof(hidden[0]); i++) {
        if (file_open(hidden[i]) != NOT_ALLOWED || file_remove(hidden[i]) != NOT_ALLOWED) {
            must_fail(hidden[i], 0);
        }
    }
    must_fail("make a program", file_create("/programs/evil"));
    must_fail("make a file in /home", file_create("/home/evil"));
    must_fail("make a kernel", file_create("/boot/evil"));
    must_fail("delete a program", file_remove("/programs/hello"));
    print(problems == 0 ? "Everything was refused\n" : "Some things were NOT refused\n");
    return problems;
}

// Check that programs running at the same time don't disturb each other. Run
// this a few times at once: naughty share a.txt &
static double calculate(double value) {
    for (int i = 1; i < 2000; i++) {
        value = value * 1.0000001 + 1.0 / i;
    }
    return value;
}

static int try_share(const char* path) {
    static uint8_t memory[65536];
    uint8_t data[700];
    uint64_t start = time_ms();
    uint8_t mark = start * 31;
    double expected = calculate(mark);
    int64_t rounds = 0;
    int64_t parts = 0;
    int64_t size;
    int file = path != NULL ? file_create(path) : -1;

    if (path != NULL && file < 0) {
        print_problem(path, file);
        return 1;
    }

    memset(memory, mark, sizeof(memory));
    while (time_ms() - start < 6000) {
        if (calculate(mark) != expected) {
            must_fail("change our numbers", 0);
            return problems;
        }
        for (size_t i = 0; i < sizeof(memory); i++) {
            if (memory[i] != mark) {
                must_fail("change our memory", 0);
                return problems;
            }
        }
        memset(memory, ++mark, sizeof(memory));
        expected = calculate(mark);
        rounds++;

        // write a bit at a time, so that every program's parts are mixed
        if (file >= 0 && rounds % 20 == 0) {
            memset(data, (uint8_t) (path[0] + parts++), sizeof(data));
            if (file_write(file, data, sizeof(data)) != sizeof(data)) {
                must_fail("write a file", 0);
                return problems;
            }
        }
    }

    if (file >= 0) {
        int64_t found = 0;

        must_fail("close the file", file_close(file) == 0 ? -1 : 0);
        file = file_open(path);
        while ((size = file_read(file, data, sizeof(data))) > 0) {
            for (int64_t i = 0; i < size; i++) {
                if (data[i] != (uint8_t) (path[0] + found)) {
                    must_fail("change our file", 0);
                    return problems;
                }
            }
            found++;
        }
        if (found != parts || size < 0) {
            must_fail("lose part of our file", 0);
            return problems;
        }
        print_number(parts * sizeof(data));
        print(" bytes written. ");
    }
    print("Nothing was disturbed in ");
    print_number(rounds);
    print(" rounds\n");
    return 0;
}

// Take all the memory there is. The kernel must keep enough for itself.
static int take_memory() {
    int64_t megabytes = 0;
    char* memory;

    while ((memory = memory_grow(1024 * 1024)) != NULL) {
        memory[0] = 1;
        memory[1024 * 1024 - 1] = 1;
        megabytes++;
    }
    print("Got ");
    print_number(megabytes);
    print(" MB\n");
    return 0;
}

int main(int argc, char** argv) {
    const char* how = argc > 1 ? argv[1] : "";
    volatile uint64_t zero = 0;

    if (strcmp(how, "null") == 0) {
        *(volatile char*) zero = 1;
    } else if (strcmp(how, "read") == 0) {
        print_number(*(volatile char*) (KERNEL + zero)); // the kernel's memory
    } else if (strcmp(how, "write") == 0) {
        *(volatile char*) (0xB8000 + zero) = 'X'; // the screen
    } else if (strcmp(how, "jump") == 0) {
        ((void (*)()) (KERNEL + zero))();
    } else if (strcmp(how, "data") == 0) {
        char code[] = { 0xC3 }; // "return", but on the stack
        ((void (*)()) ((uint64_t) code + zero))();
    } else if (strcmp(how, "code") == 0) {
        *(volatile char*) ((uint64_t) main + zero) = 1;
    } else if (strcmp(how, "divide") == 0) {
        print_number(100 / zero);
    } else if (strcmp(how, "cpu") == 0) {
        __asm__ volatile ("cli"); // turn off interrupts
    } else if (strcmp(how, "port") == 0) {
        __asm__ volatile ("outb %0, %1" : : "a"((char) 0xFE), "Nd"((uint16_t) 0x64)); // restart the computer
    } else if (strcmp(how, "fake") == 0) {
        __asm__ volatile ("int $8"); // pretend to be a double fault
    } else if (strcmp(how, "stack") == 0) {
        return use_all_stack(0);
    } else if (strcmp(how, "loop") == 0) {
        print("Running forever. Press Ctrl+C to stop.\n");
        while (1) {
        }
    } else if (strcmp(how, "calls") == 0) {
        return try_bad_calls();
    } else if (strcmp(how, "open") == 0) {
        // keep a file open for a while: nobody may delete it
        file_open("/programs/hello");
        sleep_ms(8000);
        return 0;
    } else if (strcmp(how, "share") == 0) {
        return try_share(argc > 2 ? argv[2] : NULL);
    } else if (strcmp(how, "files") == 0) {
        return try_files();
    } else if (strcmp(how, "memory") == 0) {
        return take_memory();
    } else if (strcmp(how, "file") == 0) {
        // crash while writing: the half-written file must not be kept
        int file = file_create("half.txt");
        for (int i = 0; i < 5000; i++) {
            file_write(file, "x", 1);
        }
        *(volatile char*) zero = 1;
    } else {
        print("Usage: naughty <how>, where how is one of:\n");
        print("  null read write jump data code divide cpu port fake stack\n");
        print("  loop calls files memory file open share\n");
        return 1;
    }

    set_color(LIGHT_RED, BLACK);
    print("I was NOT stopped!\n");
    return 1;
}
