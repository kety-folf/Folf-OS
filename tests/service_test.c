// Tests the text files of services. Build and run with "make test".
#include "service_file.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is_right) do { if (!(is_right)) { printf("FAILED: line %d: %s\n", __LINE__, #is_right); exit(1); } } while (0)

char to_lower(char letter) { return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter; }
bool same_name(const char* a, const char* b) {
    for (; *a != '\0' && to_lower(*a) == to_lower(*b); a++, b++) { }
    return to_lower(*a) == to_lower(*b);
}

static struct ServiceFile file;
static int line;

static const char* read(const char* text) { return service_file_read(text, strlen(text), &file, &line); }

static bool is_wrong(const char* text, int at) { return read(text) != NULL && line == at; }

static void test_reading() {
    CHECK(read("# web\r\n\r\n run   /programs/web 80 \"a b\"  \r\nafter network  db\nuser web\nfolder /home/web\nrestart yes\nstart hand") == NULL);
    CHECK(strcmp(file.run, "/programs/web 80 \"a b\"") == 0 && strcmp(file.after, "network  db") == 0);
    CHECK(strcmp(file.user, "web") == 0 && strcmp(file.folder, "/home/web") == 0 && file.is_restarted && !file.starts_at_boot);
    CHECK(read("run x") == NULL && file.starts_at_boot && !file.is_restarted && file.user[0] == '\0' && file.after[0] == '\0');

    CHECK(is_wrong("", 0) && is_wrong("user web\n", 0));
    CHECK(is_wrong("run x\nrun y", 2) && is_wrong("run x\n\nwalk y", 3) && is_wrong("run", 1) && is_wrong("run  \t", 1));
    CHECK(is_wrong("run x\nrestart maybe", 2) && is_wrong("start never\nrun x", 1) && is_wrong("run x\nfolder home", 2));
    CHECK(is_wrong("run x\nuser ninechars", 2) && is_wrong("run x\nafter a b/c", 2) && is_wrong("run x\nafter abcdefghijklmnopqrstuvwxyz", 2));

    char text[600];
    memset(text, 'x', sizeof(text));
    memcpy(text, "run ", 4);
    text[4 + SERVICE_LINE_SIZE - 1] = '\0';
    CHECK(read(text) == NULL && strlen(file.run) == SERVICE_LINE_SIZE - 1);
    text[4 + SERVICE_LINE_SIZE - 1] = 'x';
    text[4 + SERVICE_LINE_SIZE] = '\0';
    CHECK(is_wrong(text, 1));
}

static void test_names() {
    CHECK(service_file_is_name("web") && service_file_is_name("My-web_2") && service_file_is_name("abcdefghijklmnopqrstuvw"));
    CHECK(!service_file_is_name("") && !service_file_is_name("Network") && !service_file_is_name("a b") && !service_file_is_name("../x")
        && !service_file_is_name("-x") && !service_file_is_name("a.b") && !service_file_is_name("abcdefghijklmnopqrstuvwx"));
}

static void test_changing() {
    char result[SERVICE_FILE_SIZE];
    const char* text = "# start me\nrun x start\n start boot\nuser web";
    size_t size = service_file_set_start(text, strlen(text), false, result);

    CHECK(size == strlen("# start me\nrun x start\nuser web\nstart hand\n") && memcmp(result, "# start me\nrun x start\nuser web\nstart hand\n", size) == 0);
    CHECK(service_file_read(result, size, &file, &line) == NULL && !file.starts_at_boot);

    char again[SERVICE_FILE_SIZE];
    size = service_file_set_start(result, size, true, again);
    CHECK(service_file_read(again, size, &file, &line) == NULL && file.starts_at_boot && strcmp(file.user, "web") == 0);

    char large[SERVICE_FILE_SIZE];
    memset(large, '#', sizeof(large));
    CHECK(service_file_set_start(large, sizeof(large), true, result) == 0);
    CHECK(service_file_set_start(large, sizeof(large) - 12, true, result) == SERVICE_FILE_SIZE);
}

// Nothing may be read or written outside, whatever is in the file.
static void test_any_text() {
    static const char letters[] = "run after user start \n\n\t\r#/ab\"";
    srand(5);
    for (int round = 0; round < 200000; round++) {
        size_t size = rand() % 60;
        char* text = malloc(size + 1);
        char* result = malloc(SERVICE_FILE_SIZE);

        for (size_t i = 0; i < size; i++) {
            text[i] = rand() % 20 == 0 ? rand() : letters[rand() % (sizeof(letters) - 1)];
        }
        text = realloc(text, size > 0 ? size : 1);
        bool is_fine = service_file_read(text, size, &file, &line) == NULL;
        size_t new_size = service_file_set_start(text, size, true, result);
        CHECK(new_size > 0 && (!is_fine || (service_file_read(result, new_size, &file, &line) == NULL && file.starts_at_boot)));
        free(text);
        free(result);
    }
}

int main() {
    test_reading();
    test_names();
    test_changing();
    test_any_text();
    printf("All service tests passed\n");
    return 0;
}
