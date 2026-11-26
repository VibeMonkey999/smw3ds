# 3DS platform layer

Build with `tools/build-3ds.sh` from the repo root (see `docs/SETUP.md`).

| File | Role |
|---|---|
| `Makefile` | devkitARM/libctru build; compiles `src/*.c` (minus the SDL front end), `src/snes/*.c`, `smb1/`, `smbll/` and this folder |
| `main_3ds.c` | Replaces the SDL parts of `src/main.c`: globals, asset loading, input, main loop, frame-time stats |
| `video_3ds.c` | citro2d/citro3d: PPU frame → texture → quad; display modes |
| `audio_3ds.c` | ndsp output; on-demand audio thread; `RtlApuLock`/`RtlApuUnlock` |
| `platform_3ds.h` | Interfaces between the modules above |
| `include/SDL_keycode.h` | Two-type stand-in so `src/config.h` compiles without SDL |

Planned: `net_uds.c` (multiplayer transport), `romfs/` (UI art, no Nintendo data),
the layered renderer + 3D in `video_3ds.c`.

Design: `docs/ARCHITECTURE.md`.
