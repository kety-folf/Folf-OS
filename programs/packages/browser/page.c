#include "page.h"
#include "characters.h"

#define MAX_LISTS 8
#define LIST_INDENT 3
#define QUOTE_INDENT 3
#define TAB_SIZE 8

// Everything about the place we are at in the page
struct Writer {
    struct Page* page;
    int width;
    const char* place;

    bool has_line; // the last line isn't finished
    bool is_space_wanted; // before the next word
    bool is_gap_wanted; // an empty line before the next text
    uint32_t word_start; // the cell where a line can be broken
    int indent; // of the next line

    int quotes;
    int num_lists;
    int numbers[MAX_LISTS]; // of the next item, or 0 for a list without numbers
    int preformatted; // how many of these we are in
    int bold;
    int heading;
    uint16_t link;
    bool has_text; // since the link started
    bool is_hidden_broken; // an end was missing, so don't look for more

    uint32_t item_start; // the cell after the last bullet or number
    uint32_t cell_start; // where the last cell of a table started
    bool cell_had_line; // and it was not the first of its row
    bool is_button_wanted; // a [ before the next text
};

// ---- Lines ----

static struct Line* current_line(struct Writer* writer) {
    return &writer->page->lines[writer->page->num_lines - 1];
}

static void add_line(struct Writer* writer) {
    struct Page* page = writer->page;

    if (page->num_lines == page->max_lines) {
        page->is_full = true;
        return;
    }
    page->lines[page->num_lines++] = (struct Line) { .start = page->num_cells, .indent = writer->indent, .is_heading = writer->heading > 0 };
    writer->has_line = true;
    writer->word_start = page->num_cells;
}

static void end_line(struct Writer* writer) {
    writer->has_line = false;
    writer->is_space_wanted = false;
}

// A bullet or number has no text after it yet
static bool is_item_empty(const struct Writer* writer) {
    return writer->has_line && writer->item_start == writer->page->num_cells;
}

// Like the end of a paragraph. Two after each other still make one empty line.
static void end_block(struct Writer* writer) {
    if (is_item_empty(writer)) {
        return;
    }
    end_line(writer);
    writer->is_gap_wanted = writer->page->num_lines > 0;
}

static void start_line(struct Writer* writer) {
    if (writer->has_line) {
        return;
    }
    if (writer->is_gap_wanted) {
        writer->is_gap_wanted = false;
        add_line(writer);
        current_line(writer)->indent = 0;
    }
    add_line(writer);
}

static uint8_t get_color(const struct Writer* writer) {
    return writer->link != 0 ? LIGHT_CYAN : writer->heading > 0 ? YELLOW : writer->bold > 0 ? WHITE : LIGHT_GRAY;
}

static void add_cell(struct Writer* writer, char character) {
    struct Page* page = writer->page;

    if (page->num_cells == page->max_cells) {
        page->is_full = true;
    }
    if (page->is_full) {
        return;
    }
    page->cells[page->num_cells++] = (struct Cell) { character, get_color(writer), writer->link };
    current_line(writer)->length++;
}

// The line is full: continue on the next one, from the last place between words.
static void break_line(struct Writer* writer) {
    struct Page* page = writer->page;
    struct Line* line = current_line(writer);
    uint32_t start = writer->word_start;
    uint32_t moved = page->num_cells - start;

    // the next line can start further to the right than this one
    if (start == line->start || writer->preformatted > 0 || writer->indent + moved >= (uint32_t) writer->width) {
        add_line(writer); // one very long word
        return;
    }

    line->length = start - line->start;
    while (line->length > 0 && page->cells[line->start + line->length - 1].character == ' ') {
        line->length--;
    }
    add_line(writer);
    if (!page->is_full) {
        current_line(writer)->start = start;
        current_line(writer)->length = moved;
        writer->word_start = start;
    }
}

static void add_character(struct Writer* writer, char character) {
    if (writer->is_button_wanted) {
        writer->is_button_wanted = false;
        add_character(writer, '[');
        writer->is_space_wanted = false;
    }
    start_line(writer);
    if (writer->page->is_full) {
        return;
    }
    if (writer->is_space_wanted) {
        writer->is_space_wanted = false;
        if (current_line(writer)->length > 0) {
            if (current_line(writer)->indent + current_line(writer)->length + 1 < writer->width) {
                // a space before a link isn't part of it
                uint16_t link = writer->link;
                writer->link = writer->page->cells[writer->page->num_cells - 1].link == link ? link : 0;
                add_cell(writer, ' ');
                writer->link = link;
                writer->word_start = writer->page->num_cells;
            } else {
                add_line(writer);
            }
        }
    }
    if (!writer->page->is_full && current_line(writer)->indent + current_line(writer)->length >= writer->width) {
        break_line(writer);
    }
    if (!writer->page->is_full) {
        add_cell(writer, character);
        writer->has_text = true;
    }
}

static void add_text(struct Writer* writer, const char* text) {
    for (; *text != '\0'; text++) {
        if (*text == ' ') {
            writer->is_space_wanted = true;
        } else {
            add_character(writer, *text);
        }
    }
}

// Text from the page. In most places, many spaces and line ends are one space.
static void add_page_text(struct Writer* writer, const char* text, size_t length) {
    size_t position = 0;
    uint32_t last = 0;

    while (position < length && !writer->page->is_full) {
        uint32_t character = read_character(text, length, &position);

        if (writer->preformatted > 0 && (character == '\n' || character == '\t')) {
            start_line(writer);
            if (character == '\n') {
                end_line(writer);
            } else if (!writer->page->is_full) {
                do {
                    add_character(writer, ' ');
                } while (!writer->page->is_full && current_line(writer)->length % TAB_SIZE != 0);
            }
        } else if (writer->preformatted == 0 && (character == ' ' || (character >= '\t' && character <= '\r'))) {
            writer->is_space_wanted = true;
        } else {
            char one[2];
            const char* shown = to_font(character, one);

            // one ? is enough for a word that can't be shown
            if (!(shown[0] == '?' && character != '?' && last == '?')) {
                for (; *shown != '\0'; shown++) {
                    add_character(writer, *shown);
                    last = *shown;
                }
            }
            if (shown[0] != '\0') {
                last = shown[0];
            }
        }
    }
}

// ---- Tags ----

struct Tag {
    char name[12]; // lower case, and cut off if it is longer
    bool is_end;
    const char* text; // from < to >
    size_t length;
};

static char lower_case(char character) {
    return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

static bool is_letter(char character) {
    return lower_case(character) >= 'a' && lower_case(character) <= 'z';
}

static bool is_space(char character) {
    return character == ' ' || (character >= '\t' && character <= '\r');
}

static bool is_one_of(const char* name, const char* list) {
    size_t length = strlen(name);

    while (*list != '\0') {
        size_t word = 0;

        while (list[word] != '\0' && list[word] != ' ') {
            word++;
        }
        if (word == length && memcmp(name, list, length) == 0) {
            return true;
        }
        list += list[word] == ' ' ? word + 1 : word;
    }
    return false;
}

// Read the tag that starts here. False if it never ends.
static bool read_tag(const char* text, size_t length, struct Tag* tag) {
    size_t i = 1;
    size_t name = 0;
    char quote = '\0';

    tag->is_end = i < length && text[i] == '/';
    i += tag->is_end;
    while (i < length && !is_space(text[i]) && text[i] != '>' && text[i] != '/') {
        if (name < sizeof(tag->name) - 1) {
            tag->name[name++] = lower_case(text[i]);
        }
        i++;
    }
    tag->name[name] = '\0';

    // a > between quotes isn't the end, but a quote only counts after =
    bool is_value = false;
    for (; i < length; i++) {
        if (quote != '\0') {
            if (text[i] == quote) {
                quote = '\0';
                is_value = false;
            }
        } else if (text[i] == '>') {
            tag->text = text;
            tag->length = i + 1;
            return true;
        } else if (is_value && (text[i] == '"' || text[i] == '\'')) {
            quote = text[i];
        } else if (!is_space(text[i])) {
            is_value = text[i] == '=';
        }
    }
    return false;
}

// Get something like href="..." from a tag. False if it isn't there.
static bool get_attribute(const struct Tag* tag, const char* name, const char** value, size_t* value_length) {
    size_t name_length = strlen(name);
    size_t i = 1;

    while (i < tag->length && !is_space(tag->text[i]) && tag->text[i] != '>') {
        i++;
    }
    while (1) {
        while (i < tag->length && (is_space(tag->text[i]) || tag->text[i] == '/')) {
            i++;
        }
        size_t start = i;
        while (i < tag->length && !is_space(tag->text[i]) && tag->text[i] != '=' && tag->text[i] != '>' && tag->text[i] != '/') {
            i++;
        }
        size_t length = i - start;
        while (i < tag->length && is_space(tag->text[i])) {
            i++;
        }

        size_t value_start = i;
        size_t value_end = i;
        if (i < tag->length && tag->text[i] == '=') {
            i++;
            while (i < tag->length && is_space(tag->text[i])) {
                i++;
            }
            if (i < tag->length && (tag->text[i] == '"' || tag->text[i] == '\'')) {
                char quote = tag->text[i++];
                value_start = i;
                while (i < tag->length && tag->text[i] != quote) {
                    i++;
                }
                value_end = i++;
            } else {
                value_start = i;
                while (i < tag->length && !is_space(tag->text[i]) && tag->text[i] != '>') {
                    i++;
                }
                value_end = i;
            }
        } else if (length == 0) {
            return false; // the end of the tag
        }

        bool is_same = length == name_length;
        for (size_t letter = 0; is_same && letter < length; letter++) {
            is_same = lower_case(tag->text[start + letter]) == name[letter];
        }
        if (is_same) {
            *value = tag->text + value_start;
            *value_length = value_end > value_start ? value_end - value_start : 0;
            return true;
        }
    }
}

static bool has_attribute(const struct Tag* tag, const char* name) {
    const char* value;
    size_t length;

    return get_attribute(tag, name, &value, &length);
}

static bool is_attribute(const struct Tag* tag, const char* name, const char* wanted) {
    const char* value;
    size_t length;

    if (!get_attribute(tag, name, &value, &length) || length != strlen(wanted)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (lower_case(value[i]) != wanted[i]) {
            return false;
        }
    }
    return true;
}

// Does the style say that this isn't visible?
static bool is_hidden(const struct Tag* tag) {
    const char* hide = "display:none";
    const char* value;
    size_t length;
    size_t found = 0;

    if (has_attribute(tag, "hidden")) {
        return true;
    }
    if (!get_attribute(tag, "style", &value, &length)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (is_space(value[i])) {
            continue;
        }
        found = lower_case(value[i]) == hide[found] ? found + 1 : lower_case(value[i]) == hide[0];
        if (hide[found] == '\0') {
            return true;
        }
    }
    return false;
}

// ---- Skipping ----

// Find </name after here. What is in between isn't HTML. Returns the length if it
// never ends.
static size_t find_end(const char* text, size_t length, size_t position, const char* name) {
    size_t name_length = strlen(name);

    for (; position + name_length + 2 <= length; position++) {
        if (text[position] != '<' || text[position + 1] != '/') {
            continue;
        }
        size_t i = 0;
        while (i < name_length && lower_case(text[position + 2 + i]) == name[i]) {
            i++;
        }
        if (i == name_length) {
            return position;
        }
    }
    return length;
}

// Find the end of an element that can have others of the same kind in it. Returns
// 0 if it never ends.
static size_t find_matching_end(const char* text, size_t length, size_t position, const char* name) {
    int depth = 1;

    while (position < length) {
        struct Tag tag;

        if (text[position] != '<' || position + 1 == length || (text[position + 1] != '/' && !is_letter(text[position + 1]))) {
            position++;
            continue;
        }
        if (!read_tag(text + position, length - position, &tag)) {
            return 0;
        }
        position += tag.length;
        if (strcmp(tag.name, name) == 0) {
            depth += tag.is_end ? -1 : 1;
            if (depth == 0) {
                return position;
            }
        } else if (!tag.is_end && is_one_of(tag.name, "script style")) {
            position = find_end(text, length, position, tag.name);
        }
    }
    return 0;
}

// ---- What each tag does ----

// Where the text starts, inside lists and quotes
static int get_indent(const struct Writer* writer) {
    int indent = writer->quotes * QUOTE_INDENT + writer->num_lists * LIST_INDENT;

    return indent < writer->width / 2 ? indent : writer->width / 2;
}

static void start_item(struct Writer* writer) {
    int list = writer->num_lists - 1;
    int indent = get_indent(writer);

    bool has_number = list >= 0 && writer->numbers[list] > 0;

    end_line(writer);
    writer->indent = indent >= LIST_INDENT ? indent - LIST_INDENT + (has_number ? 0 : 1) : 0;
    start_line(writer);
    writer->indent = indent;
    if (has_number) {
        int number = writer->numbers[list]++;
        char text[14];
        int position = sizeof(text);

        text[--position] = '\0';
        text[--position] = ' ';
        text[--position] = '.';
        do {
            text[--position] = '0' + number % 10;
            number /= 10;
        } while (number > 0);
        add_text(writer, text + position);
    } else {
        add_text(writer, "\xF9 ");
    }
    writer->item_start = writer->page->num_cells;
}

// Cells of a table follow each other on the line. One without text, maybe with a
// picture in a <div>, must not break it.
static void start_cell(struct Writer* writer) {
    if (writer->cell_had_line && writer->cell_start == writer->page->num_cells) {
        writer->has_line = true;
        writer->is_gap_wanted = false;
    }
    writer->cell_had_line = writer->has_line;
    writer->cell_start = writer->page->num_cells;
    writer->is_space_wanted = true;
}

static void start_list(struct Writer* writer, const struct Tag* tag) {
    if (writer->num_lists == 0) {
        end_block(writer);
    }
    end_line(writer);
    if (writer->num_lists < MAX_LISTS) {
        const char* value;
        size_t length;
        int number = strcmp(tag->name, "ol") == 0;

        if (number > 0 && get_attribute(tag, "start", &value, &length) && length > 0 && length < 6) {
            int start = 0;
            for (size_t i = 0; i < length && value[i] >= '0' && value[i] <= '9'; i++) {
                start = start * 10 + (value[i] - '0');
            }
            number = start > 0 ? start : 1;
        }
        writer->numbers[writer->num_lists++] = number;
    }
    writer->indent = get_indent(writer);
}

static void end_list(struct Writer* writer) {
    if (writer->num_lists > 0) {
        writer->num_lists--;
    }
    end_line(writer);
    if (writer->num_lists == 0) {
        end_block(writer);
    }
    writer->indent = get_indent(writer);
}

static void start_link(struct Writer* writer, const struct Tag* tag) {
    struct Page* page = writer->page;
    const char* value;
    size_t length;

    writer->link = 0;
    if (!get_attribute(tag, "href", &value, &length) || page->num_links == page->max_links) {
        return;
    }
    page->links[page->num_links++] = (struct Link) { .start = value - page->text, .length = length };
    writer->link = page->num_links;
    writer->has_text = false;
}

static void show_image(struct Writer* writer, const struct Tag* tag) {
    const char* value;
    size_t length;

    if (get_attribute(tag, "alt", &value, &length) && length > 0) {
        add_text(writer, "[");
        add_page_text(writer, value, length);
        writer->is_space_wanted = false;
        add_text(writer, "]");
    } else if (writer->link != 0 && !writer->has_text) {
        add_text(writer, "[image]"); // or there would be nothing to choose
    }
}

static void show_input(struct Writer* writer, const struct Tag* tag) {
    const char* value;
    size_t length;

    if (is_attribute(tag, "type", "hidden")) {
        return;
    }
    if (is_attribute(tag, "type", "submit") || is_attribute(tag, "type", "button")) {
        if (get_attribute(tag, "value", &value, &length) && length > 0) {
            add_text(writer, " [");
            add_page_text(writer, value, length);
            add_text(writer, "] ");
        }
    } else if (!is_attribute(tag, "type", "checkbox") && !is_attribute(tag, "type", "radio")) {
        add_text(writer, " [______] ");
    }
}

static void show_rule(struct Writer* writer) {
    end_line(writer);
    start_line(writer);
    for (int i = writer->indent; i < writer->width; i++) {
        add_character(writer, 0xC4);
    }
    end_line(writer);
}

static void change(int* count, bool is_end) {
    if (!is_end) {
        (*count)++;
    } else if (*count > 0) {
        (*count)--;
    }
}

// Call after the tag did its work, because that can end the line.
static void check_place(struct Writer* writer, const struct Tag* tag) {
    struct Page* page = writer->page;
    const char* value;
    size_t length;

    if (writer->place == NULL || writer->place[0] == '\0' || page->place_line >= 0 || tag->is_end) {
        return;
    }
    if ((get_attribute(tag, "id", &value, &length) && length == strlen(writer->place) && memcmp(value, writer->place, length) == 0)
        || (strcmp(tag->name, "a") == 0 && get_attribute(tag, "name", &value, &length) && length == strlen(writer->place)
            && memcmp(value, writer->place, length) == 0)) {
        page->place_line = page->num_lines + (writer->has_line ? -1 : writer->is_gap_wanted ? 1 : 0);
    }
}

static void handle_tag(struct Writer* writer, const struct Tag* tag) {
    const char* name = tag->name;

    if (strcmp(name, "a") == 0) {
        if (tag->is_end) {
            writer->link = 0;
        } else {
            start_link(writer, tag);
        }
    } else if (strcmp(name, "br") == 0) {
        start_line(writer);
        end_line(writer);
    } else if (is_one_of(name, "h1 h2 h3 h4 h5 h6")) {
        end_block(writer);
        writer->heading = !tag->is_end;
    } else if (is_one_of(name, "b strong th")) {
        change(&writer->bold, tag->is_end);
        if (strcmp(name, "th") == 0 && !tag->is_end) {
            start_cell(writer);
        }
    } else if (strcmp(name, "td") == 0) {
        if (!tag->is_end) {
            start_cell(writer);
        }
    } else if (strcmp(name, "tr") == 0) {
        end_line(writer);
        writer->cell_had_line = false;
    } else if (strcmp(name, "pre") == 0) {
        end_block(writer);
        change(&writer->preformatted, tag->is_end);
    } else if (strcmp(name, "blockquote") == 0) {
        end_block(writer);
        change(&writer->quotes, tag->is_end);
        writer->indent = get_indent(writer);
    } else if (is_one_of(name, "ul ol menu")) {
        if (tag->is_end) {
            end_list(writer);
        } else {
            start_list(writer, tag);
        }
    } else if (strcmp(name, "li") == 0) {
        if (tag->is_end) {
            end_line(writer);
        } else {
            start_item(writer);
        }
    } else if (is_one_of(name, "p table dl figure")) {
        end_block(writer);
    } else if (is_one_of(name, "div dt dd section article header footer main nav aside form caption figcaption address details summary fieldset center title body")) {
        if (!is_item_empty(writer)) {
            end_line(writer);
        }
    } else if (strcmp(name, "hr") == 0) {
        show_rule(writer);
    } else if (strcmp(name, "img") == 0) {
        show_image(writer, tag);
    } else if (strcmp(name, "input") == 0) {
        show_input(writer, tag);
    } else if (strcmp(name, "button") == 0) {
        if (!tag->is_end) {
            writer->is_space_wanted = true;
            writer->is_button_wanted = true;
        } else if (!writer->is_button_wanted) {
            writer->is_space_wanted = false;
            add_text(writer, "] ");
        }
        writer->is_button_wanted = !tag->is_end;
    } else if (strcmp(name, "base") == 0) {
        const char* value;
        size_t length;

        if (writer->page->base_length == 0 && get_attribute(tag, "href", &value, &length)) {
            writer->page->base_start = value - writer->page->text;
            writer->page->base_length = length;
        }
    }
}

// ---- The whole page ----

static void read_title(struct Page* page, size_t start, size_t end) {
    size_t length = 0;
    bool is_space_wanted = false;

    if (page->title[0] != '\0') {
        return; // pictures can have titles too
    }
    while (start < end) {
        uint32_t character = read_character(page->text, end, &start);
        char one[2];

        if (character == ' ' || (character >= '\t' && character <= '\r')) {
            is_space_wanted = length > 0;
            continue;
        }
        for (const char* shown = to_font(character, one); *shown != '\0'; shown++) {
            if (length + 2 >= sizeof(page->title)) {
                return;
            }
            if (is_space_wanted) {
                page->title[length++] = ' ';
                is_space_wanted = false;
            }
            page->title[length++] = *shown;
            page->title[length] = '\0';
        }
    }
}

// Something that isn't text starts here. Returns where to go on.
static size_t read_markup(struct Writer* writer, size_t position) {
    struct Page* page = writer->page;
    const char* text = page->text + position;
    size_t left = page->size - position;
    struct Tag tag;

    if (left >= 4 && memcmp(text, "<!--", 4) == 0) {
        for (size_t i = 4; i + 3 <= left; i++) {
            if (memcmp(text + i, "-->", 3) == 0) {
                return position + i + 3;
            }
        }
        return page->size;
    }
    if (!read_tag(text, left, &tag)) {
        return page->size;
    }
    position += tag.length;
    if (tag.is_end) {
        handle_tag(writer, &tag);
        return position;
    }

    if (strcmp(tag.name, "title") == 0) {
        size_t end = find_end(page->text, page->size, position, "title");
        read_title(page, position, end);
        return end;
    }
    if (is_one_of(tag.name, "script style template svg math iframe select textarea object video audio canvas")) {
        bool is_empty = tag.length >= 2 && tag.text[tag.length - 2] == '/' && is_one_of(tag.name, "svg math");
        return is_empty ? position : find_end(page->text, page->size, position, tag.name);
    }
    // only for elements that always have an end
    if (!writer->is_hidden_broken && is_one_of(tag.name, "div span section nav ul ol a table aside header footer form button label") && is_hidden(&tag)) {
        size_t end = find_matching_end(page->text, page->size, position, tag.name);
        if (end != 0) {
            return end;
        }
        writer->is_hidden_broken = true;
    }
    handle_tag(writer, &tag);
    check_place(writer, &tag);
    return position;
}

static void find_link_lines(struct Page* page) {
    for (uint32_t i = 0; i < page->num_links; i++) {
        page->links[i].first_line = UINT32_MAX;
    }
    for (uint32_t number = 0; number < page->num_lines; number++) {
        const struct Line* line = &page->lines[number];

        for (uint32_t i = line->start; i < line->start + line->length; i++) {
            if (page->cells[i].link != 0) {
                struct Link* link = &page->links[page->cells[i].link - 1];
                link->first_line = link->first_line == UINT32_MAX ? number : link->first_line;
                link->last_line = number;
            }
        }
    }
}

void page_lay_out(struct Page* page, int width, const char* place, bool is_plain) {
    struct Writer writer = { .page = page, .width = width < MIN_PAGE_WIDTH ? MIN_PAGE_WIDTH : width, .place = place, .preformatted = is_plain };
    size_t position = 0;

    page->num_cells = 0;
    page->num_lines = 0;
    page->num_links = 0;
    page->is_full = false;
    page->title[0] = '\0';
    page->base_length = 0;
    page->place_line = -1;

    while (position < page->size && !page->is_full) {
        size_t end = position;

        // text goes on until something that looks like a tag
        while (end < page->size && (is_plain || page->text[end] != '<' || end + 1 == page->size
            || (page->text[end + 1] != '/' && page->text[end + 1] != '!' && page->text[end + 1] != '?' && !is_letter(page->text[end + 1])))) {
            end++;
        }
        add_page_text(&writer, page->text + position, end - position);
        position = end < page->size ? read_markup(&writer, end) : end;
    }
    find_link_lines(page);
}
