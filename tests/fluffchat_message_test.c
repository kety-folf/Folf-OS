// Tests for the messages of Fluffchat. Runs on the build machine: make test
#include "../programs/packages/fluffchat/message.h"
#include "../programs/packages/fluffchat/blowfish.h"
#include "fluffchat_messages.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define DATE "02/01/2027 19:40"
#define COUNT (sizeof(from_python) / sizeof(from_python[0]))

static size_t from_hex(uint8_t* to, const char* hex) {
    size_t size = strlen(hex) / 2;
    for (size_t i = 0; i < size; i++) {
        unsigned int value;
        CHECK(sscanf(hex + 2 * i, "%2x", &value) == 1);
        to[i] = value;
    }
    return size;
}

// Opens everything in the data, and puts the lines after each other.
static void open_all(const uint8_t* data, size_t size, char* all, size_t room) {
    all[0] = '\0';
    while (size > 0) {
        uint8_t* exact = malloc(size); // so that reading too much is noticed
        char* text = malloc(size);
        memcpy(exact, data, size);
        size_t used = message_open(exact, size, text);
        CHECK(used > 0 && used <= size);
        char line[MESSAGE_SIZE];
        message_show(text, line, sizeof(line));
        CHECK(strlen(all) + strlen(line) + 2 < room);
        sprintf(all + strlen(all), "%s\n", line);
        free(exact);
        free(text);
        data += used;
        size -= used;
    }
}

static void test_cipher() {
    // From the test vectors of Eric Young
    uint8_t block[8], expected[8], plain[8];
    blowfish_start("\x01\x23\x45\x67\x89\xAB\xCD\xEF", 8);
    from_hex(plain, "1111111111111111");
    from_hex(expected, "61F9C3802281B096");
    blowfish_encrypt(block, plain);
    CHECK(memcmp(block, expected, 8) == 0);
    blowfish_decrypt(block, block);
    CHECK(memcmp(block, plain, 8) == 0);
}

static void test_python() {
    for (size_t i = 0; i < COUNT; i++) {
        uint8_t expected[MESSAGE_SIZE], made[MESSAGE_SIZE];
        char line[2000], wanted[2000];
        size_t size = from_hex(expected, from_python[i].bytes);
        CHECK(message_make(made, DATE, from_python[i].name, from_python[i].text) == size);
        CHECK(memcmp(made, expected, size) == 0);
        open_all(expected, size, line, sizeof(line));
        sprintf(wanted, DATE " %s: %s\n", from_python[i].name, from_python[i].text);
        CHECK(strcmp(line, wanted) == 0);
    }
    uint8_t data[MESSAGE_SIZE];
    char line[2000];
    open_all(data, from_hex(data, python_letters), line, sizeof(line));
    CHECK(strcmp(line, DATE " k?: ?" "?!\n") == 0);
}

static void test_other_key() {
    uint8_t data[MESSAGE_SIZE], made[MESSAGE_SIZE];
    char text[MESSAGE_SIZE], line[2000];
    size_t size = from_hex(data, python_other_key);
    message_start(other_key);
    CHECK(message_make(made, DATE, "kety", "another key") == size && memcmp(made, data, size) == 0);
    open_all(data, size, line, sizeof(line));
    CHECK(strcmp(line, DATE " kety: another key\n") == 0);
    message_start(longest_key);
    CHECK(strlen(longest_key) == MESSAGE_KEY_SIZE - 1);
    CHECK(message_open(data, size, text) == 0); // with the wrong key
    size = from_hex(data, python_longest_key);
    CHECK(message_make(made, DATE, "kety", "another key") == size && memcmp(made, data, size) == 0);
}

// Messages that arrive together must still be told apart, whatever their lengths are.
static void test_together() {
    for (int round = 0; round < 20000; round++) {
        uint8_t data[8 * MESSAGE_SIZE];
        static char wanted[20000], lines[20000];
        size_t size = 0;
        int count = 1 + rand() % 5;
        wanted[0] = '\0';
        for (int i = 0; i < count; i++) {
            char text[MESSAGE_TEXT_SIZE];
            int length = rand() % (rand() % 8 == 0 ? MESSAGE_TEXT_SIZE : 40);
            for (int j = 0; j < length; j++) text[j] = '!' + rand() % 94;
            text[length] = '\0';
            size += message_make(data + size, DATE, "kety", text);
            sprintf(wanted + strlen(wanted), DATE " kety: %s\n", text);
        }
        open_all(data, size, lines, sizeof(lines));
        CHECK(strcmp(lines, wanted) == 0);
    }
}

static void test_limits() {
    uint8_t made[MESSAGE_SIZE];
    char name[MESSAGE_NAME_SIZE], text[MESSAGE_TEXT_SIZE], line[2000];
    memset(name, 'n', sizeof(name)); name[sizeof(name) - 1] = '\0';
    memset(text, 't', sizeof(text)); text[sizeof(text) - 1] = '\0';
    size_t size = message_make(made, DATE, name, text);
    CHECK(size <= MESSAGE_SIZE);
    open_all(made, size, line, sizeof(line));
    CHECK(strlen(line) == strlen(DATE) + 1 + strlen(name) + 2 + strlen(text) + 1); // nothing is cut
    // without a date, for an older Folf-OS
    size = message_make(made, "", "a", "b");
    open_all(made, size, line, sizeof(line));
    CHECK(strcmp(line, "a: b\n") == 0);
}

// A piece of a message must not look like a whole one.
static void test_pieces() {
    uint8_t made[MESSAGE_SIZE];
    char text[MESSAGE_SIZE];
    for (size_t length = 0; length < 200; length++) {
        char said[201];
        memset(said, 'x', length); said[length] = '\0';
        size_t size = message_make(made, DATE, "kety", said);
        for (size_t part = 0; part < size; part++) CHECK(message_open(made, part, text) == 0);
        CHECK(message_open(made, size, text) == size);
    }
}

static void test_nonsense() {
    for (int i = 0; i < 200000; i++) {
        size_t size = rand() % 64;
        uint8_t* data = malloc(size + 1);
        char* text = malloc(size + 1);
        for (size_t j = 0; j < size; j++) data[j] = rand();
        CHECK(message_open(data, size, text) == 0);
        free(data);
        free(text);
    }
    const char* plain = "[2027-01-02 19:40:00] kety<SEP>hi"; // from the console version
    char text[100];
    CHECK(message_open((const uint8_t*) plain, strlen(plain), text) == 0);
}

int main() {
    test_cipher();
    test_other_key();
    message_start(MESSAGE_USUAL_KEY);
    test_python();
    test_together();
    test_limits();
    test_pieces();
    test_nonsense();
    printf("fluffchat messages: ok\n");
    return 0;
}
