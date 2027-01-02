#pragma once

#include "sockets.h"

#include <stdbool.h>

// Linux programs with windows talk to an X11 server. Ours is a program (see docs/x11.md),
// and the desktop starts it when the first one wants to connect.

// Is this the name of that server? Linux programs know two, and it becomes the one that ours uses.
bool x11_is_server(struct SocketAddress* address);

// May the current program use it? Services can't: they would see everything that is typed.
bool x11_is_allowed();

// Ask the desktop to start the server. False if there is no desktop.
bool x11_want();
