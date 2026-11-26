// Minimal stand-in for SDL's SDL_keycode.h on 3DS.
//
// src/config.h includes <SDL_keycode.h> for the keyboard-mapping prototypes. The 3DS build
// doesn't use SDL or compile src/config.c, so only the two types are needed for that
// header to parse.
#pragma once
#include <stddef.h>  // the real header pulls this in via SDL_stdinc.h; src/ relies on it
#include <stdint.h>

typedef int32_t SDL_Keycode;
typedef int SDL_Keymod;
