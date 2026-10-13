#ifndef JDSP_LINUX_LIVEPROG_ADAPTER_H
#define JDSP_LINUX_LIVEPROG_ADAPTER_H
#include "Effects/liveprogRuntime.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Linux-owned facade. Control calls serialize complete shared operations.
 * Stop future callers and discard candidates before close/destroy. Process is
 * one nonblocking attempt with caller-owned, disjoint writable stereo spans. */
typedef struct JDSP_LiveprogAdapter JDSP_LiveprogAdapter;
JDSP_LiveprogAdapter *JDSP_LiveprogCreate(float rate,size_t capacity);
LiveProgRuntimeResult JDSP_LiveprogPrepare(JDSP_LiveprogAdapter *,const char *,LiveProgCandidate **,LiveProgDiagnostic *);
LiveProgRuntimeResult JDSP_LiveprogTryPublish(JDSP_LiveprogAdapter *,LiveProgCandidate **);
/* Replacement intent changes only on successful publication, with admission closed. */
LiveProgRuntimeResult JDSP_LiveprogTryPublishConfigured(JDSP_LiveprogAdapter *,LiveProgCandidate **,int configured);
LiveProgRuntimeResult JDSP_LiveprogDiscard(JDSP_LiveprogAdapter *,LiveProgCandidate **);
LiveProgRuntimeResult JDSP_LiveprogConfigure(JDSP_LiveprogAdapter *,const LiveProgRuntimeFormat *,int force);
LiveProgAudioBlockResult JDSP_LiveprogProcess(JDSP_LiveprogAdapter *,const LiveProgAudioBlock *);
LiveProgRuntimeResult JDSP_LiveprogSetEnabled(JDSP_LiveprogAdapter *,int enabled);
LiveProgRuntimeResult JDSP_LiveprogSetFrozen(JDSP_LiveprogAdapter *,int frozen);
LiveProgRuntimeResult JDSP_LiveprogGetSlotInfo(JDSP_LiveprogAdapter *,LiveProgSlotInfo *);
LiveProgRuntimeResult JDSP_LiveprogSetParameter(JDSP_LiveprogAdapter *,const char *,float,LiveProgParameterResult *);
LiveProgRuntimeResult JDSP_LiveprogGetVariable(JDSP_LiveprogAdapter *,const char *,float *);
LiveProgRuntimeResult JDSP_LiveprogCopyVariables(JDSP_LiveprogAdapter *,LiveProgVariableSnapshot *,size_t,size_t *);
LiveProgRuntimeResult JDSP_LiveprogGetInfo(JDSP_LiveprogAdapter *,LiveProgRuntimeInfo *);
LiveProgRuntimeResult JDSP_LiveprogGetStats(JDSP_LiveprogAdapter *,LiveProgProcessingStats *);
LiveProgRuntimeResult JDSP_LiveprogReclaim(JDSP_LiveprogAdapter *,size_t *);
LiveProgRuntimeResult JDSP_LiveprogBeginClose(JDSP_LiveprogAdapter *);
LiveProgRuntimeResult JDSP_LiveprogDestroy(JDSP_LiveprogAdapter **);
#ifdef JDSP_TEST_HOOKS
LiveProgRuntimeResult JDSP_LiveprogAcquireForTests(JDSP_LiveprogAdapter *);
LiveProgRuntimeResult JDSP_LiveprogReleaseForTests(JDSP_LiveprogAdapter *);
LiveProgRuntimeResult JDSP_LiveprogSetRevisionForTests(JDSP_LiveprogAdapter *,uint64_t);
/* Test-only observer runs after publication releases native locks. Set only quiescent. */
void JDSP_LiveprogSetPublishBarrierForTests(JDSP_LiveprogAdapter *,void (*)(LiveProgRuntimeResult,void *),void *);
void JDSP_LiveprogSetReleaseBarrierForTests(JDSP_LiveprogAdapter *,void (*)(void *),void *);
void JDSP_LiveprogSetPrepareBarrierForTests(JDSP_LiveprogAdapter *,void (*)(int,void *),void *);
#endif
#ifdef __cplusplus
}
#endif
#endif
