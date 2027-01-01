#pragma once

#include "fat.h"
#include "uefi.h"

// Use the file system that the loader was started from.
bool disk_open(struct BootServices* boot, Handle image, struct FatVolume* volume);
