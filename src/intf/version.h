#pragma once

// Raise both for every version that goes on the web. "update" only installs a
// higher number; the version is what people see.
#define SYSTEM_NUMBER 28
#define SYSTEM_VERSION "3.7"

#define VERSION_TEXT(number) VERSION_TEXT_OF(number)
#define VERSION_TEXT_OF(number) #number

// tools/packages.py looks for this in kernel.bin
#define SYSTEM_TEXT "Folf-OS version " SYSTEM_VERSION ", number " VERSION_TEXT(SYSTEM_NUMBER)
