// Names of SMW's normal sprites (see sprite_names.c). Only built with SMW_CHEATS.
#pragma once
#include "types.h"

enum { kSpriteName_Count = 0xC9, kSpriteName_MaxLen = 12, kSpriteName_FullMaxLen = 26 };

// The sprite's name in capitals, at most kSpriteName_MaxLen characters, or NULL for
// numbers past the sprite tables (0xC9-0xFF).
const char *SpriteName(uint8 sprite);
// The same, at most kSpriteName_FullMaxLen characters ("GREEN KOOPA WITHOUT SHELL").
const char *SpriteFullName(uint8 sprite);
