/*
 * PC replacement for the PsyQ <libmcrd.h>: the asynchronous memory card
 * library, written natively (port/src/psx/libmcrd.c) on the card files of
 * card.c. Each call starts an operation; MemCardSync reports its result.
 */
#ifndef PSX_LIBMCRD_H
#define PSX_LIBMCRD_H
#include <sys/types.h>
#include "kernel.h"
#include "psxapi.h"

PSX_DECLS_BEGIN

#define McFuncExist     1
#define McFuncAccept    2
#define McFuncReadFile  3
#define McFuncWriteFile 4
#define McFuncReadData  5
#define McFuncWriteData 6

#define McErrNone         0
#define McErrCardNotExist 1
#define McErrCardInvalid  2
#define McErrNewCard      3
#define McErrNotFormat    4
#define McErrFileNotExist 5
#define McErrAlreadyExist 6
#define McErrBlockFull    7

PSXAPI void MemCardInit(long val);
PSXAPI void MemCardEnd(void);
PSXAPI void MemCardStart(void);
PSXAPI void MemCardStop(void);
PSXAPI long MemCardExist(long chan);
PSXAPI long MemCardAccept(long chan);
PSXAPI long MemCardReadFile(long chan, char *file, unsigned long *adrs, long ofs, long bytes);
PSXAPI long MemCardWriteFile(long chan, char *file, unsigned long *adrs, long ofs, long bytes);
PSXAPI long MemCardCreateFile(long chan, char *file, long blocks);
PSXAPI long MemCardDeleteFile(long chan, char *file);
PSXAPI long MemCardFormat(long chan);
PSXAPI void MemCardClose(void);
PSXAPI long MemCardSync(long mode, long *cmds, long *result);
PSXAPI long MemCardGetDirentry(long chan, char *name, struct DIRENTRY *dir, long *files, long ofs, long max);

PSX_DECLS_END
#endif
