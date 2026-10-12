#ifndef JDSP_LIVEPROG_RUNTIME_H
#define JDSP_LIVEPROG_RUNTIME_H
#include "liveprogBank.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Opt-in facade: one serialized control owner and one whole-bank processing
 * lease. Prepare may overlap processing; other bank access requires admission.
 * BUSY means retry on the control side, never wait on the processing side.
 * Opaque handles have unique ownership: do not copy/alias or concurrently use
 * them. Host pointer lifetime must stop future callers before final destroy.
 * Static/no-worker admission is limited; other builtin/resource/latency and
 * platform guarantees still require separate validation. Legacy bank unchanged. */
typedef struct LiveProgRuntime LiveProgRuntime;
typedef struct LiveProgCandidate LiveProgCandidate;
typedef struct LiveProgProcessingLease LiveProgProcessingLease;
typedef enum { LIVEPROG_RUNTIME_INVALID=-1, LIVEPROG_RUNTIME_BUSY=0,
    LIVEPROG_RUNTIME_OK=1, LIVEPROG_RUNTIME_CLOSED=-2, LIVEPROG_RUNTIME_STALE=-3,
    LIVEPROG_RUNTIME_REJECTED=-4, LIVEPROG_RUNTIME_FAILED=-5 } LiveProgRuntimeResult;
typedef struct { float effectiveRate;size_t frameCapacity;unsigned int channels; } LiveProgRuntimeFormat;
typedef struct { unsigned int slotCount;LiveProgRuntimeFormat format;uint64_t revision; } LiveProgRuntimeInfo;
/* Host guarantees real writable storage for both disjoint channel spans.
 * The runtime validates the declaration, not C object provenance/lifetime. */
typedef struct { float *left,*right;size_t frames,writableFrames; } LiveProgAudioBlock;
typedef enum { LIVEPROG_BLOCK_INVALID=-1,LIVEPROG_BLOCK_BYPASSED=0,
    LIVEPROG_BLOCK_PROCESSED=1,LIVEPROG_BLOCK_CAPACITY_SILENCED=2 } LiveProgAudioBlockResult;
typedef struct { uint64_t overflowBlockCount,nonfiniteSampleCount; } LiveProgProcessingStats;
LiveProgRuntime *LiveProgRuntimeCreate(unsigned int slots,const LiveProgRuntimeFormat *format);
/* Allocate reusable lease storage on control side, before processing. */
LiveProgProcessingLease *LiveProgProcessingLeaseCreate(void);
LiveProgRuntimeResult LiveProgProcessingLeaseDestroy(LiveProgProcessingLease **lease);
LiveProgRuntimeResult LiveProgRuntimeTryAcquire(LiveProgRuntime *runtime,LiveProgProcessingLease *lease);
/* Caller provides each planar channel for min(frames,captured capacity) frames.
 * Over-capacity clears only that bounded prefix and executes no EEL. Valid
 * disabled/unloaded slots bypass. Failed acquisition has no buffers to silence. */
LiveProgProcessResult LiveProgProcessingLeaseProcessSlot(LiveProgProcessingLease *lease,
    unsigned int slot,float *left,float *right,size_t frames);
/* Sized whole-chain API. Invalid declarations touch nothing, including mask.
 * Valid overflow clears exactly submitted frames before any EEL runs; counted
 * once per call. In-capacity processing leaves storage after frames untouched.
 * Optional mask receives bits of actually processed slots, or zero for bypass
 * and capacity silence. No compile/allocation/reclamation or admission wait. */
LiveProgAudioBlockResult LiveProgProcessingLeaseProcessBlock(LiveProgProcessingLease *lease,
    const LiveProgAudioBlock *block,unsigned int *processedSlots);
/* Admission-protected copy. Failure leaves output untouched. Counters persist
 * across reload/format changes and saturate at UINT64_MAX. Overflow counts sized
 * block calls only; the legacy prefix-only API does not certify full silence. */
LiveProgRuntimeResult LiveProgRuntimeGetProcessingStats(LiveProgRuntime *runtime,
    LiveProgProcessingStats *stats);
LiveProgRuntimeResult LiveProgProcessingLeaseRelease(LiveProgProcessingLease *lease);
/* out must start NULL; loadResult receives legacy load codes when attempted.
 * Prepare compiles/initializes outside admission. All control calls, including
 * the complete prepare call, must be serialized by the host. */
LiveProgRuntimeResult LiveProgRuntimePrepare(LiveProgRuntime *runtime,unsigned int slot,
    const char *source,LiveProgCandidate **out,int *loadResult,char *error,size_t errorSize);
/* Optional caller-owned diagnostic. BUSY/CLOSED leave it untouched. */
LiveProgRuntimeResult LiveProgRuntimePrepareWithDiagnostic(LiveProgRuntime *runtime,unsigned int slot,
    const char *source,LiveProgCandidate **out,LiveProgDiagnostic *diagnostic);
/* Publish consumes only on OK; any failure retains candidate. Preserves enable,
 * resets only replaced slot defaults/overrides, retires old state without free. */
LiveProgRuntimeResult LiveProgRuntimePublish(LiveProgRuntime *runtime,LiveProgCandidate **candidate);
LiveProgRuntimeResult LiveProgCandidateDiscard(LiveProgCandidate **candidate);
/* Control-side only; may reclaim retired programs while a later lease runs. */
LiveProgRuntimeResult LiveProgRuntimeReclaim(LiveProgRuntime *runtime,size_t *reclaimed);
/* Close stops future admission. Existing lease can finish; discard/reclaim are
 * allowed after close. Destroy requires closed idle, no outstanding candidates,
 * and externally stopped callers. Release never destroys or joins anything. */
LiveProgRuntimeResult LiveProgRuntimeBeginClose(LiveProgRuntime *runtime);
LiveProgRuntimeResult LiveProgRuntimeDestroy(LiveProgRuntime **runtime);
LiveProgRuntimeResult LiveProgRuntimeGetInfo(LiveProgRuntime *runtime,LiveProgRuntimeInfo *info);
LiveProgRuntimeResult LiveProgRuntimeGetSlotInfo(LiveProgRuntime *runtime,unsigned int slot,LiveProgSlotInfo *info);
LiveProgRuntimeResult LiveProgRuntimeGetVariable(LiveProgRuntime *runtime,unsigned int slot,const char *name,float *value);
/* Bank copy/query storage contract applies. One admission covers count/copy.
 * REJECTED means small capacity: sets required and leaves entries intact.
 * INVALID/BUSY/CLOSED leave both outputs intact; no revision change. */
LiveProgRuntimeResult LiveProgRuntimeCopyVariables(LiveProgRuntime *runtime,
    unsigned int slot,LiveProgVariableSnapshot *entries,size_t capacity,size_t *required);
LiveProgRuntimeResult LiveProgRuntimeSetEnabled(LiveProgRuntime *runtime,unsigned int slot,int enabled);
/* APPLIED advances revision; RELOAD_REQUIRED and rejected values do not.
 * BUSY/CLOSED and revision overflow leave the optional outcome untouched. */
LiveProgRuntimeResult LiveProgRuntimeSetParameter(LiveProgRuntime *runtime,unsigned int slot,
    const char *name,float value,LiveProgParameterResult *outcome);
/* Rate/force reruns init -> overrides -> slider on loaded slots. Capacity-only
 * retains history. Identical nonforced format is a no-op. Control execution
 * denies new processing admission; hosts retry BUSY outside their callback. */
LiveProgRuntimeResult LiveProgRuntimeConfigure(LiveProgRuntime *runtime,
    const LiveProgRuntimeFormat *format,int force);
#ifdef JDSP_TEST_HOOKS
LiveProgRuntimeResult LiveProgRuntimeSetProcessingStatsForTests(LiveProgRuntime *runtime,
    const LiveProgProcessingStats *stats);
LiveProgRuntimeResult LiveProgRuntimeSetRevisionForTests(LiveProgRuntime *runtime,uint64_t revision);
void LiveProgRuntimeFailNextCandidateAllocationForTests(void);
#endif
#ifdef __cplusplus
}
#endif
#endif
