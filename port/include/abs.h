/* PC replacement for the PsyQ <abs.h>. */
#ifndef PSX_ABS_H
#define PSX_ABS_H
#include <stdlib.h>
#ifndef ABS
#define ABS(x) (((x) >= 0) ? (x) : (-(x)))
#endif
#endif
