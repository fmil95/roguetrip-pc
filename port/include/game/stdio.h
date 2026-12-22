/* See stdlib.h. */
#ifndef GAME_STDIO_H
#define GAME_STDIO_H
#include <stddef.h>
#include "psxapi.h"
PSX_DECLS_BEGIN
int printf(const char *fmt, ...);
int sprintf(char *buf, const char *fmt, ...);
PSX_DECLS_END
#endif
