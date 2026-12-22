/* PC replacement for the PsyQ <strings.h>. */
#ifndef PSX_STRINGS_H
#define PSX_STRINGS_H
#include <string.h>
#define bzero(p, n) memset((p), 0, (n))
#define bcopy(s, d, n) memmove((d), (s), (n))
#define bcmp(a, b, n) memcmp((a), (b), (n))
#endif
