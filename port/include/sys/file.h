/* PC replacement for the PsyQ <sys/file.h>: open() flags of the PS1 BIOS. */
#ifndef PSX_SYS_FILE_H
#define PSX_SYS_FILE_H

#define FREAD   0x0001
#define FWRITE  0x0002
#define FNBLOCK 0x0004
#define FRLOCK  0x0010
#define FWLOCK  0x0020
#define FAPPEND 0x0100
#define FCREAT  0x0200
#define FTRUNC  0x0400
#define FSCAN   0x1000
#define FRCOM   0x2000
#define FNBUF   0x4000
#define FASYNC  0x8000

#endif /* PSX_SYS_FILE_H */
