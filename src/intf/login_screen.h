#pragma once

#include "accounts.h"

// The login screen with pictures and the mouse. gui_open must have worked before. It is
// still open afterwards.

enum LoginEnd {
    LOGIN_DONE,
    LOGIN_TEXT, // someone wants the text screen instead
    LOGIN_RESTART,
    LOGIN_SHUT_DOWN,
};

#define WRONG_PASSWORD_WAIT 2000 // ms. Makes guessing slow.

// Wait until someone logs in or chooses something else. The account is only for
// LOGIN_DONE. The notice is shown at the bottom, unless it is NULL.
enum LoginEnd login_screen_run(const char* notice, const struct Account** account);
