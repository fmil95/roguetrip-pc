/*
 * psxapi.h: how the native PsyQ replacement (psx.dll) exports its functions.
 * The game imports them through the import library's thunks, so nothing is
 * needed on its side. The game is C++ and the library C: every header wraps
 * its declarations in PSX_DECLS_BEGIN/END.
 */
#ifndef PSXAPI_H
#define PSXAPI_H

#ifdef PSX_BUILDING_DLL
#define PSXAPI __declspec(dllexport)
#else
#define PSXAPI
#endif

#ifdef __cplusplus
#define PSX_DECLS_BEGIN extern "C" {
#define PSX_DECLS_END }
#define PSX_ANYARGS ... /* what () means in a C prototype */
#else
#define PSX_DECLS_BEGIN
#define PSX_DECLS_END
#define PSX_ANYARGS
#endif

#endif /* PSXAPI_H */
