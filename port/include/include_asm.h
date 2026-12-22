/* PC build: every function is in C, so INCLUDE_ASM never emits anything.
 * The NON_MATCHING C versions are compiled instead (see CMakeLists.txt). */
#ifndef PSX_INCLUDE_ASM_H
#define PSX_INCLUDE_ASM_H
#define INCLUDE_ASM(folder, name)
#define INCLUDE_RODATA(folder, name)
#endif
