#ifndef JDSP_LIVEPROG_DIAGNOSTIC_H
#define JDSP_LIVEPROG_DIAGNOSTIC_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { LIVEPROG_SECTION_NONE=0,LIVEPROG_SECTION_INIT=1,LIVEPROG_SECTION_SLIDER=2,LIVEPROG_SECTION_BLOCK=3,LIVEPROG_SECTION_SAMPLE=4 } LiveProgSection;
typedef enum { LIVEPROG_DIAGNOSTIC_NONE=0,LIVEPROG_DIAGNOSTIC_INVALID_ARGUMENT=1,LIVEPROG_DIAGNOSTIC_MISSING_SAMPLE=2,LIVEPROG_DIAGNOSTIC_DUPLICATE_SECTION=3,LIVEPROG_DIAGNOSTIC_UNSUPPORTED_SECTION=4,LIVEPROG_DIAGNOSTIC_MALFORMED_MARKER=5,LIVEPROG_DIAGNOSTIC_COMPILE=6,LIVEPROG_DIAGNOSTIC_ALLOCATION=7 } LiveProgDiagnosticKind;
/* Owned message; locations are one-based, zero means unavailable. */
typedef struct { LiveProgDiagnosticKind kind;LiveProgSection section;size_t sourceLine,sectionLine;int loadResult;char message[256]; } LiveProgDiagnostic;
#ifdef __cplusplus
}
#endif
#endif
