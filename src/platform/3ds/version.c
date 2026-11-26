// The port's version (VERSION at the repo root) and the git revision it was built from.
// The Makefile passes both as -D flags to this file only, so a new commit recompiles just
// this file instead of the whole game.
#include "platform_3ds.h"

#ifndef SMW3DS_VERSION
#define SMW3DS_VERSION "?"
#endif
#ifndef SMW3DS_GIT_REV
#define SMW3DS_GIT_REV "unknown"
#endif

const char g_smw3ds_version[] = SMW3DS_VERSION;
const char g_smw3ds_git_rev[] = SMW3DS_GIT_REV;
