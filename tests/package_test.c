// Tests for the package list. Runs on the build machine: make test
#include "../src/impl/kernel/package_list.c"
#include "../src/impl/kernel/signed_text.c"
#include "../src/impl/kernel/system_version.c"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// A list made by tools/packages.py, with a key that is only for tests.
#define TEST_KEY "28c5114f1961514305873a014e920d69a8b0b087a361cea260d44ab89ea29b24"
#define TEST_LIST "folf-packages 1\nsignature 50085f2f62decae1e49309450a0c67954781ad7c24c0c15ca75f0339ab36ba412cb254a0a0d3940d5269cd0d5eb903c8f98ce2295a1f6a59bbfa55e088a9790b\n" \
    "number 42\n" \
    "package hello 1.0 8544 abababababababababababababababababababababababababababababababab Says hello\n" \
    "package snake2 0.9b 16777216 0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f A game: eat & grow!\n"

#define HASH "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

static struct PackageList list;

// Copy to memory of exactly the right size, so that reading too far is noticed.
static const char* read_signed(const char* data, uint32_t size, const uint8_t key[32]) {
    char* copy = malloc(size + 1);
    memcpy(copy + 1, data, size); // also at an odd address
    const char* problem = package_list_read(copy + 1, size, key, &list);
    free(copy);
    return problem;
}

static const char* read_part(const char* data, uint32_t size) {
    char* copy = malloc(size + 1);
    memcpy(copy + 1, data, size);
    const char* problem = read_packages((struct Text) { copy + 1, copy + 1 + size }, &list);
    free(copy);
    return problem;
}

static const char* read_system(const char* data, uint32_t size) {
    static struct SystemVersion system;
    char* copy = malloc(size + 1);
    memcpy(copy + 1, data, size);
    const char* problem = read_signed_part((struct Text) { copy + 1, copy + 1 + size }, &system);
    free(copy);
    if (problem == NULL) CHECK(system.size > 0 && system.size <= MAX_KERNEL_SIZE && strlen(system.version) < 9 && strlen(system.about) < 71);
    return problem;
}

static void test_system() {
    const char* good = "system 2\nversion 1.1\nkernel 192080 " HASH "\nabout Adds a clock\n";
    CHECK(read_system(good, strlen(good)) == NULL);
    for (uint32_t i = 0; i < strlen(good); i++) CHECK(read_system(good, i) != NULL);
    const char* bad[] = { "system 2\nversion 1.1\nkernel 0 " HASH "\nabout x\n", "system 2\nversion 1.1\nkernel 16777217 " HASH "\nabout x\n",
        "system 2\nversion 1.1\nkernel 5 " HASH "\nabout x\nmore\n", "system 2\nversion 123456789\nkernel 5 " HASH "\nabout x\n", "number 2\nversion 1.1\nkernel 5 " HASH "\nabout x\n" };
    for (int i = 0; i < 5; i++) CHECK(read_system(bad[i], strlen(bad[i])) != NULL);
    for (int round = 0; round < 200000; round++) {
        char text[200];
        memcpy(text, good, strlen(good));
        for (int i = rand() % 4; i >= 0; i--) text[rand() % strlen(good)] = rand() % 2 ? rand() : " \n0a"[rand() % 4];
        read_system(text, strlen(good));
    }
}

int main() {
    test_system();

    uint8_t key[32];
    char text[40000];
    uint32_t size = strlen(TEST_LIST);
    struct Text key_text = { TEST_KEY, TEST_KEY + 64 };
    CHECK(text_read_hex(&key_text, key, 32));

    CHECK(read_signed(TEST_LIST, size, key) == NULL);
    CHECK(list.number == 42 && list.count == 2);
    const struct Package* package = package_list_find(&list, "snake2");
    CHECK(package == &list.packages[1] && package->size == 16777216 && package->hash[31] == 0x0F);
    CHECK(strcmp(package->version, "0.9b") == 0 && strcmp(package->description, "A game: eat & grow!") == 0);
    CHECK(package_list_find(&list, "snake") == NULL && package_list_find(&list, "") == NULL);

    struct SystemVersion system;
    CHECK(system_version_read(TEST_LIST, size, key, &system) != NULL);

    // any change must be noticed
    for (uint32_t i = 0; i < size; i++) {
        memcpy(text, TEST_LIST, size);
        text[i] ^= 1 << rand() % 7;
        CHECK(read_signed(text, size, key) != NULL);
        CHECK(read_signed(TEST_LIST, i, key) != NULL);
    }
    memcpy(text, TEST_LIST, size);
    memcpy(text + size, "package evil 1 1 " HASH " x\n", 84);
    CHECK(read_signed(text, size + 84, key) != NULL);
    key[5] ^= 1;
    CHECK(read_signed(TEST_LIST, size, key) != NULL);

    // mistakes in the part that is signed
    const char* good[] = { "number 1\n", "number 999999999999999999\n", "number 1\npackage a 1 1 " HASH " x\n",
        "number 1\npackage abcdefgh 12345678 1 " HASH " 123456789012345678901234567890123456789012345\n" };
    for (int i = 0; i < 4; i++) CHECK(read_part(good[i], strlen(good[i])) == NULL);
    const char* bad[] = { "", "number\n", "number 1", "number -1\n", "number 1000000000000000000\n", "number 1\n\n", "number 1\npackage\n",
        "number 1\npackage A 1 1 " HASH " x\n", "number 1\npackage ../a 1 1 " HASH " x\n", "number 1\npackage a.b 1 1 " HASH " x\n",
        "number 1\npackage abcdefghi 1 1 " HASH " x\n", "number 1\npackage a 123456789 1 " HASH " x\n", "number 1\npackage a 1 0 " HASH " x\n",
        "number 1\npackage a 1 16777217 " HASH " x\n", "number 1\npackage a 1 4294967297 " HASH " x\n", "number 1\npackage a 1 1 0" HASH " x\n",
        "number 1\npackage a 1 1 " HASH "\n", "number 1\npackage a 1 1 " HASH " \n", "number 1\npackage a 1 1 " HASH " x", "number 1\npackage a 1 1 " HASH " x\x1b[2J\n",
        "number 1\npackage a 1 1 " HASH " x\r\n", "number 1\npackage a 1 1 " HASH " 1234567890123456789012345678901234567890123456\n",
        "number 1\npackage a 1 1 " HASH " x\npackage a 2 1 " HASH " x\n" };
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) CHECK(read_part(bad[i], strlen(bad[i])) != NULL);

    // as many as there can be, and one more
    for (int count = 100; count <= 101; count++) {
        int length = sprintf(text, "number 1\n");
        for (int i = 0; i < count; i++) length += sprintf(text + length, "package p%d 1 1 " HASH " x\n", i);
        CHECK((read_part(text, length) == NULL) == (count == 100));
    }

    // noise
    const char* start = "number 1\npackage a 1 1 " HASH " x\npackage b 1 1 " HASH " x\n";
    size = strlen(start);
    for (int round = 0; round < 200000; round++) {
        memcpy(text, start, size);
        for (int i = rand() % 4; i >= 0; i--) text[rand() % size] = rand() % 2 ? rand() : " \n0a"[rand() % 4];
        read_part(text, rand() % 2 ? size : rand() % size);
    }
    printf("package list: all tests passed\n");
    return 0;
}
