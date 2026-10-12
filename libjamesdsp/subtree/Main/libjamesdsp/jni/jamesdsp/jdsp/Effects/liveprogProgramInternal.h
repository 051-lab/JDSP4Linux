#ifndef JDSP_LIVEPROG_PROGRAM_INTERNAL_H
#define JDSP_LIVEPROG_PROGRAM_INTERNAL_H
#include "liveprogBank.h"
#include <stdint.h>
/* Raw scalar count is captured before the shared loop sanitizes output. */
LiveProgProcessResult LiveProgBankProcessSlotCounted(LiveProgBank *bank,
    unsigned int slot,float *left,float *right,size_t frames,uint64_t *nonfiniteCount);
/* Private control-side ownership. Exchange requires complete bank exclusion.
 * On success the container owns the old program. Never destroy on audio side. */
typedef struct LiveProgPreparedProgram LiveProgPreparedProgram;
int LiveProgProgramPrepare(float rate,const char *source,int restricted,
    LiveProgPreparedProgram **out,char *error,size_t errorSize);
int LiveProgProgramPrepareWithDiagnostic(float rate,const char *source,int restricted,
    LiveProgPreparedProgram **out,LiveProgDiagnostic *diagnostic);
void LiveProgProgramDestroy(LiveProgPreparedProgram *program);
int LiveProgBankExchangePrepared(LiveProgBank *bank,unsigned int slot,
    LiveProgPreparedProgram *program);
/* Nonmutating shared validation used to reserve a runtime revision first. */
LiveProgParameterResult LiveProgBankCheckParameter(LiveProgBank *bank,unsigned int slot,
    const char *name,float value);
#ifdef JDSP_TEST_HOOKS
typedef void (*LiveProgLifecycleObserverForTests)(unsigned int slot,const char *event,void *opaque);
/* Thread-local; callback returns normally and never reenters control/compiler. */
void LiveProgProgramSetLifecycleObserverForTests(LiveProgLifecycleObserverForTests observer,void *opaque);
void LiveProgProgramFailAfterSectionsForTests(unsigned int completed);
#endif
#endif
