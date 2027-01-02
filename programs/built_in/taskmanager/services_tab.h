#pragma once

#include <stdbool.h>

// The list of services in the task manager.

void services_tab_open(bool can_change); // each time it is shown
void services_tab_update(); // from time to time
void services_tab_draw(int first_row); // everything from this row on
void services_tab_handle_key(int key);
