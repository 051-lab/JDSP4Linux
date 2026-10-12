#ifndef JDSP_LIVEPROG_SOURCE_INTERNAL_H
#define JDSP_LIVEPROG_SOURCE_INTERNAL_H
#include "liveprogDiagnostic.h"
enum { LIVEPROG_SOURCE_SECTION_COUNT=4 };
/* Borrowed unmodified slices, in init/slider/block/sample order. */
typedef struct { const char *start;size_t length,markerLine,bodyLine;int present,hasCode; } LiveProgSourceSection;
int LiveProgSourceParse(const char *source,LiveProgSourceSection sections[LIVEPROG_SOURCE_SECTION_COUNT],LiveProgDiagnostic *diagnostic);
#endif
