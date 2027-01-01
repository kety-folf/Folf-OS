// Tests for the web browser. Runs on the build machine: make test
#include "folf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../programs/packages/browser/characters.c"
#include "../programs/packages/browser/address.c"
#undef COUNT
#include "../programs/packages/browser/page.c"

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- Addresses ----

static void check_join(const char* base, const char* link, const char* wanted) {
    char address[ADDRESS_SIZE] = "";
    char* exact = malloc(strlen(link)); // the sanitizer sees anything read after it
    memcpy(exact, link, strlen(link));
    bool worked = join_address(base, exact, strlen(link), address);
    if (worked != (wanted != NULL) || (worked && strcmp(address, wanted) != 0)) {
        printf("FAILED: %s + %s = %s, not %s\n", base, link, worked ? address : "nothing", wanted);
        exit(1);
    }
    free(exact);
}

static void test_addresses() {
    const char* base = "https://a.org/b/c/d?q=1#x";
    const char* tests[][2] = { { "e", "https://a.org/b/c/e" }, { "./e", "https://a.org/b/c/e" }, { "../e", "https://a.org/b/e" },
        { "../../../../e", "https://a.org/e" }, { "..", "https://a.org/b/" }, { ".", "https://a.org/b/c/" }, { "/e", "https://a.org/e" },
        { "//x.y/z", "https://x.y/z" }, { "?r=2", "https://a.org/b/c/d?r=2" }, { "#y", "https://a.org/b/c/d?q=1#y" },
        { "", "https://a.org/b/c/d?q=1" }, { "http://x.y", "http://x.y" }, { "HTTPS://x.y/Z", "HTTPS://x.y/Z" }, { "mailto:a@b.c", NULL },
        { "javascript:void(0)", NULL }, { "e?a=1&amp;b=2", "https://a.org/b/c/e?a=1&b=2" }, { " e f ", "https://a.org/b/c/e%20f" },
        { "\xC3\xA9", "https://a.org/b/c/%C3%A9" }, { "e:f/g", NULL }, { "./e:f", "https://a.org/b/c/e:f" }, { "e/../f?x=/../y", "https://a.org/b/c/f?x=/../y" },
        { "a\nb", "https://a.org/b/c/ab" }, { "/a//b", "https://a.org/a//b" } };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) check_join(base, tests[i][0], tests[i][1]);
    check_join("http://a.org", "b", "http://a.org/b");
    check_join("http://a.org", "//c.d/", "http://c.d/");
    check_join("http://a.org?x", "b", "http://a.org/b");
    char address[ADDRESS_SIZE], big[3000];
    CHECK(complete_address("  a.org/b c ", address) && !strcmp(address, "https://a.org/b%20c"));
    CHECK(complete_address("http://a.org", address) && !strcmp(address, "http://a.org"));
    CHECK(!complete_address("  ", address));
    memset(big, 'a', sizeof(big)); big[2999] = 0;
    CHECK(!complete_address(big, address) && !join_address(base, big, 2999, address));
}

// ---- Pages ----

static struct Page page;
static void lay_out(const char* text, size_t size, int width, const char* place, bool is_plain, uint32_t room) {
    static char* exact; static struct Cell* cells; static struct Line* lines; static struct Link* links;
    free(exact); free(cells); free(lines); free(links);
    exact = malloc(size + !size); memcpy(exact, text, size);
    page = (struct Page) { .text = exact, .size = size, .max_cells = room, .max_lines = room / 4 + 1, .max_links = room / 8 + 1 };
    cells = page.cells = malloc((page.max_cells + 1) * sizeof(*cells)); lines = page.lines = malloc(page.max_lines * sizeof(*lines)); links = page.links = malloc(page.max_links * sizeof(*links));
    page_lay_out(&page, width, place, is_plain);

    // whatever the page is, this must be right
    CHECK(page.num_cells <= page.max_cells && page.num_lines <= page.max_lines && page.num_links <= page.max_links);
    if (width < MIN_PAGE_WIDTH) width = MIN_PAGE_WIDTH;
    for (uint32_t i = 0; i < page.num_lines; i++) {
        CHECK(page.lines[i].start + page.lines[i].length <= page.num_cells);
        CHECK(page.lines[i].indent + page.lines[i].length <= width);
        for (uint32_t j = 0; j < page.lines[i].length; j++) CHECK(page.cells[page.lines[i].start + j].link <= page.num_links);
    }
    for (uint32_t i = 0; i < page.num_links; i++) CHECK(page.links[i].start + page.links[i].length <= size);
    CHECK(page.base_start + page.base_length <= size && page.place_line <= (int64_t) page.num_lines + 1);
}

static const char* get_text() {
    static char text[1000000];
    size_t length = 0;
    for (uint32_t i = 0; i < page.num_lines; i++) {
        for (int j = 0; j < page.lines[i].indent; j++) text[length++] = ' ';
        for (int j = 0; j < page.lines[i].length; j++) text[length++] = page.cells[page.lines[i].start + j].character;
        text[length++] = '\n';
        CHECK(length < sizeof(text) - 500);
    }
    text[length] = 0;
    return text;
}

static void check_page(const char* html, const char* wanted) {
    lay_out(html, strlen(html), 20, "here", false, 10000);
    if (strcmp(get_text(), wanted) != 0) {
        printf("FAILED: %s\n---- got\n%s---- not\n%s", html, get_text(), wanted);
        exit(1);
    }
}

static void test_pages() {
    check_page("", "");
    check_page("  Hello \n  world  ", "Hello world\n");
    check_page("one two three four five six", "one two three four\nfive six\n");
    check_page("12345678901234567890 a", "12345678901234567890\na\n");
    check_page("a 123456789012345678901234567890 b", "a\n12345678901234567890\n1234567890 b\n");
    check_page("<p>a</p><p>b<p>c", "a\n\nb\n\nc\n");
    check_page("<div><div>a</div></div><div>b</div>", "a\nb\n");
    check_page("a<br>b<br><br>c", "a\nb\n\nc\n");
    check_page("<ul><li>a<li>b long enough to break<ul><li>c</ul></ul>d", " \xF9 a\n \xF9 b long enough to\n   break\n    \xF9 c\n\nd\n");
    check_page("<ol start=9><li>a</li><li>b</li></ol>", "9. a\n10. b\n");
    check_page("<pre>a  b\n\n c\td</pre>", "a  b\n\n c      d\n");
    check_page("a<script>x<b></script>b<style>c</style><!-- d --> e", "ab e\n");
    check_page("a < b & c &lt; &amp;amp; &#65;&#x42; &bogus; &nbsp;x", "a < b & c < &amp; AB\n&bogus;  x\n");
    check_page("<a href='x'>l</a>&copy; \xE2\x80\x9Cq\xE2\x80\x9D \xC3\xA9\xE9", "l(c) \"q\" \x82\x82\n");
    check_page("\xE4\xBD\xA0\xE5\xA5\xBD??", "???\n");
    check_page("<img alt='a b'><a href=x><img></a>", "[a b][image]\n");
    check_page("<div hidden>a<div>b</div>c</div>d", "d\n");
    check_page("<div style='x:y; Display : none'>a</div>d<span hidden>never", "dnever\n");
    check_page("<a title='>' href=\"b>c\">l</a>", "l\n");
    CHECK(page.num_links == 1 && page.links[0].length == 3 && !memcmp(page.text + page.links[0].start, "b>c", 3));
    check_page("a <a href=x>b c</a> d", "a b c d\n");
    CHECK(!page.cells[1].link && page.cells[2].link && page.cells[3].link && !page.cells[5].link);
    check_page("<table><tr><td>a<td>b<tr><td>c</table>", "a b\nc\n");
    check_page("<table><tr><td>1.<td><center><div></div></center><td>a<tr><td><div></div><td>b</table>", "1. a\nb\n");
    check_page("<ul><li><div><p>a</p></div></li><li><div>b</div><div>c</div></ul>", " \xF9 a\n\n \xF9 b\n   c\n");
    check_page("<ul><li></li><li>a</ul>", " \xF9\n \xF9 a\n");
    check_page("a<button> </button>b<button>c d</button>e", "a b [c d] e\n");
    check_page("<title> A  &amp; B </title><h1>h</h1><p id=here>t", "h\n\nt\n");
    CHECK(!strcmp(page.title, "A & B") && page.lines[0].is_heading && page.place_line == 2);
    check_page("a<", "a<\n");
    check_page("a<b", "a\n");
    check_page("a<hr>b", "a\n\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\nb\n");
    lay_out("a <b>\n\nc", 9, 20, NULL, true, 1000);
    CHECK(!strcmp(get_text(), "a <b>\n\nc\n"));
}

// Broken pages, made of parts that could go wrong
static void test_broken_pages() {
    const char* parts[] = { "<", ">", "</", "<a href=", "'", "\"", "=", "/>", "<li>", "<ul>", "</ul>", "<ol start=99999>", "<pre>", "</pre>", "<blockquote>", "\n", "\t", " ",
        "word", "<div hidden>", "</div>", "<div>", "<!--", "-->", "&", "&#", "&#x", ";", "&amp;", "<title>", "</title>", "<script>", "</script>", "<td>", "<tr>", "<h1>", "</h1>",
        "<hr>", "<br>", "\xE2\x80", "\xC3\xA9", "\xFF", "<base href=x>", "<img alt='y z'>", "<p id=here>", "</a>", "longlonglonglonglonglongword", "<input>", "<button>", "\x01" };
    for (int round = 0; round < 60000; round++) {
        char text[2000];
        size_t length = 0;
        for (int i = rand() % 60; i > 0; i--) {
            const char* part = parts[rand() % (sizeof(parts) / sizeof(parts[0]))];
            memcpy(text + length, part, strlen(part));
            length += strlen(part);
        }
        if (rand() % 4 == 0) for (size_t i = 0; i < length; i++) if (rand() % 10 == 0) text[i] = rand();
        if (length > 0) length -= rand() % length / 4;
        lay_out(text, length, rand() % 60, rand() % 2 ? "here" : NULL, rand() % 8 == 0, rand() % 3 ? 5000 : rand() % 200);
        for (uint32_t i = 0; i < page.num_links; i++) {
            char address[ADDRESS_SIZE], again[ADDRESS_SIZE];
            if (join_address("http://a.b/c/d", page.text + page.links[i].start, page.links[i].length, address)) {
                CHECK(strlen(address) < ADDRESS_SIZE && join_address(address, "../x?y", 6, again));
            }
        }
    }
}

// Big pages that are made to be slow
static void test_slow_pages() {
    const char* parts[] = { "<", "<a \"", "<div hidden>", "<div>", "&", "<script>", "<!--", "<ul>", "<a href='", "a", "<div hidden><div>", "<a style='display:nondisplay:nondisplay:non'>" };
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        static char text[1000000];
        size_t part = strlen(parts[i]);
        for (size_t j = 0; j + part <= sizeof(text); j += part) memcpy(text + j, parts[i], part);
        lay_out(text, sizeof(text), 80, "here", false, 500000);
    }
}

int main(int argc, char** argv) {
    if (argc > 2) { // show a file, to try real pages: browser_test page.html 80
        static char text[4000000];
        FILE* file = fopen(argv[1], "rb");
        size_t size = fread(text, 1, sizeof(text), file);
        fclose(file);
        lay_out(text, size, atoi(argv[2]), NULL, false, 1000000);
        printf("TITLE %s, %u lines, %u links, %u cells\n%s", page.title, page.num_lines, page.num_links, page.num_cells, get_text());
        return 0;
    }
    test_addresses();
    test_pages();
    test_broken_pages();
    test_slow_pages();
    printf("browser: all tests passed\n");
}
