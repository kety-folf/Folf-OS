#pragma once

#include "installed.h"

// Puts the files of packages on the disk, and takes them away again. All of these say
// what went wrong, and then return false.

// Unpack a downloaded package. It is only finished after put_finish, because it can have
// links to files of packages that come later. Folf-OS has no links, so they become copies.
bool put_package(const struct Package* package, const struct Buffer* deb, struct Text needs, bool is_asked);

// Say that a new version of this comes later, so nothing may copy its files yet.
void put_expect(const struct Package* package);

bool put_finish();

bool put_remove(struct Installed* installed);

// Version 1.0 of this program put programs in /programs, where those of Folf-OS are.
bool put_move_programs();
