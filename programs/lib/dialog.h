#pragma once

#include "paint.h"

// Small boxes on top of a window that is drawn with paint.h. Each waits until it is answered,
// and the window has to be drawn again afterwards.

// Draws the whole window without showing it. The boxes need that when it gets another size.
typedef void (*DrawWindow)();
void dialog_start(DrawWindow draw_window);

void dialog_tell(const char* title, const char* text);
bool dialog_confirm(const char* title, const char* text, const char* yes);

// Let someone choose between buttons, also with the arrow keys. Returns the number of one, or -1 if they don't want to.
int dialog_choose(const char* title, const char* text, const char* const* buttons, int count);

// Change a text. False if it is empty then, or if they don't want to. The question can have
// two rows.
bool dialog_ask(const char* title, char* text, size_t size);
bool dialog_ask_about(const char* title, const char* question, char* text, size_t size);

// ---- To make other boxes ----

struct Box { // in cells
    int column;
    int row;
    int columns;
    int rows;
};

void dialog_draw_window();
void dialog_draw_frame(struct Box box);

// In the middle of the window, with a title. Nothing else can be clicked.
struct Box dialog_draw_box(const char* title, int rows);

// Wait for a key. The size of the window can change meanwhile.
int dialog_read_key();
