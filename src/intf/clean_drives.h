#pragma once

// Drives with exFAT say when they are being changed. Say that they are fine again when nothing
// has changed for a second or two, so that they can be pulled out.
void clean_drives_start();

// The same right now, before the computer goes off.
void clean_drives_now();
