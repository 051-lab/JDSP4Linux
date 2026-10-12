/* Shared control/processing ownership; no VM pointers escape this module. */
#include "liveprogRuntime.h"
#include "liveprogProgramInternal.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

enum { PROCESSING=1, CLOSING=2, CONTROL=4 };
struct LiveProgCandidate {
    LiveProgRuntime *owner;
    LiveProgPreparedProgram *program;
    struct LiveProgCandidate *next;
    unsigned int slot;
    uint64_t revision;
};
struct LiveProgRuntime {
    _Atomic unsigned int admission;
    LiveProgBank *bank;
    unsigned int slots;
    LiveProgRuntimeFormat format;
    uint64_t revision;
    LiveProgProcessingLease *activeLease;
    LiveProgProcessingStats processingStats;
    /* These lists/counts are control-owned, never touched by processing. */
    size_t outstanding;
    LiveProgCandidate *retired;
};
struct LiveProgProcessingLease {
    LiveProgRuntime *owner;
    LiveProgRuntimeFormat format;
    uint64_t revision;
};
#ifdef JDSP_TEST_HOOKS
static _Thread_local int failNextCandidateAllocation;
void LiveProgRuntimeFailNextCandidateAllocationForTests(void)
{ failNextCandidateAllocation=1; }
#endif
static int validFormat(const LiveProgRuntimeFormat *f)
{ return f && isfinite(f->effectiveRate) && f->effectiveRate>0 && f->frameCapacity>0 && f->channels==2; }
static LiveProgRuntimeResult controlEnter(LiveProgRuntime *r)
{
    unsigned int expected=0;
    if(atomic_compare_exchange_strong_explicit(&r->admission,&expected,CONTROL,memory_order_acquire,memory_order_relaxed)) return LIVEPROG_RUNTIME_OK;
    return expected&CLOSING ? LIVEPROG_RUNTIME_CLOSED : LIVEPROG_RUNTIME_BUSY;
}
static void controlLeave(LiveProgRuntime *r)
{ atomic_fetch_and_explicit(&r->admission,~(unsigned int)CONTROL,memory_order_release); }
LiveProgRuntime *LiveProgRuntimeCreate(unsigned int slots,const LiveProgRuntimeFormat *format)
{
    if(slots<1 || slots>4 || !validFormat(format)) return NULL;
    LiveProgRuntime *r=calloc(1,sizeof(*r));if(!r) return NULL;
    atomic_init(&r->admission,0);
    if(!atomic_is_lock_free(&r->admission)) { free(r);return NULL; }
    r->bank=LiveProgBankCreate(slots,format->effectiveRate);
    if(!r->bank) { free(r);return NULL; }
    r->slots=slots;r->format=*format;r->revision=1;return r;
}
LiveProgProcessingLease *LiveProgProcessingLeaseCreate(void)
{ return calloc(1,sizeof(LiveProgProcessingLease)); }
LiveProgRuntimeResult LiveProgProcessingLeaseDestroy(LiveProgProcessingLease **out)
{
    if(!out || !*out) return LIVEPROG_RUNTIME_OK;
    if((*out)->owner) return LIVEPROG_RUNTIME_BUSY;
    free(*out);*out=NULL;return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeTryAcquire(LiveProgRuntime *r,LiveProgProcessingLease *lease)
{
    if(!r || !lease || lease->owner) return LIVEPROG_RUNTIME_INVALID;
    unsigned int expected=0;
    if(!atomic_compare_exchange_strong_explicit(&r->admission,&expected,PROCESSING,memory_order_acquire,memory_order_relaxed))
        return expected&CLOSING ? LIVEPROG_RUNTIME_CLOSED : LIVEPROG_RUNTIME_BUSY;
    lease->owner=r;lease->format=r->format;lease->revision=r->revision;r->activeLease=lease;
    return LIVEPROG_RUNTIME_OK;
}
static void addCount(uint64_t *total,uint64_t delta)
{ *total=delta>UINT64_MAX-*total ? UINT64_MAX : *total+delta; }
static LiveProgProcessResult processCounted(LiveProgRuntime *r,unsigned slot,float *left,float *right,size_t frames)
{
    uint64_t nonfinite=0;
    LiveProgProcessResult result=LiveProgBankProcessSlotCounted(r->bank,slot,left,right,frames,&nonfinite);
    addCount(&r->processingStats.nonfiniteSampleCount,nonfinite);
    return result;
}
LiveProgProcessResult LiveProgProcessingLeaseProcessSlot(LiveProgProcessingLease *lease,unsigned int slot,float *left,float *right,size_t frames)
{
    if(!lease || !lease->owner || !left || !right || !frames) return LIVEPROG_PROCESS_REJECTED;
    LiveProgRuntime *r=lease->owner;
    if(r->activeLease!=lease || slot>=r->slots) return LIVEPROG_PROCESS_REJECTED;
    if(frames>lease->format.frameCapacity) {
        for(size_t i=0;i<lease->format.frameCapacity;i++) left[i]=right[i]=0;
        return LIVEPROG_PROCESS_REJECTED;
    }
    return processCounted(r,slot,left,right,frames);
}
static int validBlock(const LiveProgAudioBlock *block)
{
    if(!block || !block->left || !block->right || !block->frames ||
       block->frames>block->writableFrames || block->writableFrames>SIZE_MAX/sizeof(float)) return 0;
    size_t bytes=block->writableFrames*sizeof(float);
    uintptr_t left=(uintptr_t)block->left,right=(uintptr_t)block->right;
    if(left%_Alignof(float) || right%_Alignof(float)) return 0;
    if(bytes>UINTPTR_MAX-left || bytes>UINTPTR_MAX-right) return 0;
    return left+bytes<=right || right+bytes<=left;
}
LiveProgAudioBlockResult LiveProgProcessingLeaseProcessBlock(LiveProgProcessingLease *lease,
    const LiveProgAudioBlock *block,unsigned int *processedSlots)
{
    if(!lease || !lease->owner || lease->owner->activeLease!=lease || !validBlock(block))
        return LIVEPROG_BLOCK_INVALID;
    LiveProgRuntime *r=lease->owner;
    unsigned int mask=0;
    if(block->frames>lease->format.frameCapacity) {
        for(size_t i=0;i<block->frames;i++) block->left[i]=block->right[i]=0;
        addCount(&r->processingStats.overflowBlockCount,1);
        if(processedSlots) *processedSlots=0;
        return LIVEPROG_BLOCK_CAPACITY_SILENCED;
    }
    for(unsigned int slot=0;slot<r->slots;slot++) {
        LiveProgProcessResult result=processCounted(r,slot,block->left,block->right,block->frames);
        if(result==LIVEPROG_PROCESS_PROCESSED) mask|=1u<<slot;
    }
    if(processedSlots) *processedSlots=mask;
    return mask ? LIVEPROG_BLOCK_PROCESSED : LIVEPROG_BLOCK_BYPASSED;
}
LiveProgRuntimeResult LiveProgRuntimeGetProcessingStats(LiveProgRuntime *r,LiveProgProcessingStats *stats)
{
    if(!r || !stats) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    *stats=r->processingStats;controlLeave(r);return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgProcessingLeaseRelease(LiveProgProcessingLease *lease)
{
    if(!lease || !lease->owner) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntime *r=lease->owner;
    if(r->activeLease!=lease) return LIVEPROG_RUNTIME_INVALID;
    r->activeLease=NULL;lease->owner=NULL;
    /* Last access to r: closing control owner may destroy after this release. */
    atomic_fetch_and_explicit(&r->admission,~(unsigned int)PROCESSING,memory_order_release);
    return LIVEPROG_RUNTIME_OK;
}
static void prepareDiagnostic(LiveProgDiagnostic *d,int code,LiveProgDiagnosticKind kind,const char *message)
{
    if(d) { memset(d,0,sizeof(*d));d->kind=kind;d->loadResult=code;snprintf(d->message,sizeof(d->message),"%s",message); }
}
LiveProgRuntimeResult LiveProgRuntimePrepareWithDiagnostic(LiveProgRuntime *r,unsigned int slot,const char *source,LiveProgCandidate **out,LiveProgDiagnostic *diagnostic)
{
    if(!r || slot>=r->slots || !source || !out || *out) {
        prepareDiagnostic(diagnostic,-9,LIVEPROG_DIAGNOSTIC_INVALID_ARGUMENT,"Invalid LiveProg bank, slot or source");return LIVEPROG_RUNTIME_INVALID;
    }
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    float rate=r->format.effectiveRate;uint64_t revision=r->revision;controlLeave(r);
    LiveProgCandidate *candidate=NULL;
#ifdef JDSP_TEST_HOOKS
    if(failNextCandidateAllocation) failNextCandidateAllocation=0;
    else
#endif
    candidate=calloc(1,sizeof(*candidate));
    if(!candidate) { prepareDiagnostic(diagnostic,-7,LIVEPROG_DIAGNOSTIC_ALLOCATION,"Failed to allocate LiveProg candidate");return LIVEPROG_RUNTIME_FAILED; }
    int code=LiveProgProgramPrepareWithDiagnostic(rate,source,1,&candidate->program,diagnostic);
    if(code<0) { free(candidate);return LIVEPROG_RUNTIME_FAILED; }
    candidate->owner=r;candidate->slot=slot;candidate->revision=revision;r->outstanding++;*out=candidate;
    return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimePrepare(LiveProgRuntime *r,unsigned int slot,const char *source,LiveProgCandidate **out,int *loadResult,char *error,size_t errorSize)
{
    LiveProgDiagnostic d;
    LiveProgRuntimeResult result=LiveProgRuntimePrepareWithDiagnostic(r,slot,source,out,&d);
    if(result!=LIVEPROG_RUNTIME_BUSY && result!=LIVEPROG_RUNTIME_CLOSED) {
        if(loadResult) *loadResult=d.loadResult;
        if(error && errorSize) snprintf(error,errorSize,"%s",d.message);
    }
    return result;
}

LiveProgRuntimeResult LiveProgRuntimePublish(LiveProgRuntime *r,LiveProgCandidate **out)
{
    if(!r || !out || !*out || (*out)->owner!=r) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    LiveProgCandidate *c=*out;
    if(c->revision!=r->revision) result=LIVEPROG_RUNTIME_STALE;
    else if(r->revision==UINT64_MAX) result=LIVEPROG_RUNTIME_REJECTED;
    else if(!LiveProgBankExchangePrepared(r->bank,c->slot,c->program)) result=LIVEPROG_RUNTIME_REJECTED;
    else { r->revision++;r->outstanding--;c->next=r->retired;r->retired=c;*out=NULL; }
    controlLeave(r);return result;
}
LiveProgRuntimeResult LiveProgCandidateDiscard(LiveProgCandidate **out)
{
    if(!out || !*out) return LIVEPROG_RUNTIME_OK;
    LiveProgCandidate *c=*out;LiveProgProgramDestroy(c->program);c->owner->outstanding--;free(c);*out=NULL;
    return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeReclaim(LiveProgRuntime *r,size_t *reclaimed)
{
    if(!r) return LIVEPROG_RUNTIME_INVALID;
    LiveProgCandidate *c=r->retired;r->retired=NULL;size_t count=0;
    while(c) { LiveProgCandidate *next=c->next;LiveProgProgramDestroy(c->program);free(c);c=next;count++; }
    if(reclaimed) *reclaimed=count;
    return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeBeginClose(LiveProgRuntime *r)
{
    if(!r) return LIVEPROG_RUNTIME_INVALID;
    atomic_fetch_or_explicit(&r->admission,CLOSING,memory_order_acq_rel);return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeDestroy(LiveProgRuntime **out)
{
    if(!out || !*out) return LIVEPROG_RUNTIME_OK;
    LiveProgRuntime *r=*out;
    if(!(atomic_load_explicit(&r->admission,memory_order_acquire)&CLOSING)) return LIVEPROG_RUNTIME_INVALID;
    if(r->outstanding) return LIVEPROG_RUNTIME_BUSY;
    unsigned int expected=CLOSING;
    if(!atomic_compare_exchange_strong_explicit(&r->admission,&expected,CLOSING|CONTROL,memory_order_acquire,memory_order_relaxed)) return LIVEPROG_RUNTIME_BUSY;
    LiveProgRuntimeReclaim(r,NULL);LiveProgBankDestroy(r->bank);free(r);*out=NULL;return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeGetInfo(LiveProgRuntime *r,LiveProgRuntimeInfo *info)
{
    if(!r || !info) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    *info=(LiveProgRuntimeInfo){r->slots,r->format,r->revision};controlLeave(r);return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeGetSlotInfo(LiveProgRuntime *r,unsigned int slot,LiveProgSlotInfo *info)
{
    if(!r || slot>=r->slots || !info) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    int ok=LiveProgBankGetSlotInfo(r->bank,slot,info);controlLeave(r);return ok ? LIVEPROG_RUNTIME_OK : LIVEPROG_RUNTIME_REJECTED;
}
LiveProgRuntimeResult LiveProgRuntimeGetVariable(LiveProgRuntime *r,unsigned int slot,const char *name,float *value)
{
    if(!r || slot>=r->slots || !name || !value) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    int ok=LiveProgBankGetVariable(r->bank,slot,name,value);controlLeave(r);return ok ? LIVEPROG_RUNTIME_OK : LIVEPROG_RUNTIME_REJECTED;
}
LiveProgRuntimeResult LiveProgRuntimeCopyVariables(LiveProgRuntime *r,unsigned int slot,
    LiveProgVariableSnapshot *entries,size_t capacity,size_t *required)
{
    if(!r || slot>=r->slots || !required ||
       (entries ? capacity==0 : capacity!=0) || capacity>SIZE_MAX/sizeof(*entries)) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    int copied=LiveProgBankCopyVariables(r->bank,slot,entries,capacity,required);
    controlLeave(r);
    return copied==1 ? LIVEPROG_RUNTIME_OK : copied==-1 ? LIVEPROG_RUNTIME_REJECTED : LIVEPROG_RUNTIME_INVALID;
}
LiveProgRuntimeResult LiveProgRuntimeSetEnabled(LiveProgRuntime *r,unsigned int slot,int enabled)
{
    if(!r || slot>=r->slots) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    LiveProgSlotInfo info;LiveProgBankGetSlotInfo(r->bank,slot,&info);
    if(enabled && !info.loaded) result=LIVEPROG_RUNTIME_REJECTED;
    else if(info.enabled!=!!enabled) {
        if(r->revision==UINT64_MAX) result=LIVEPROG_RUNTIME_REJECTED;
        else { LiveProgBankSetEnabled(r->bank,slot,enabled);r->revision++; }
    }
    controlLeave(r);return result;
}

LiveProgRuntimeResult LiveProgRuntimeSetParameter(LiveProgRuntime *r,unsigned int slot,const char *name,float value,LiveProgParameterResult *outcome)
{
    if(!r || slot>=r->slots || !name) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    LiveProgParameterResult checked=LiveProgBankCheckParameter(r->bank,slot,name,value);
    if(checked==LIVEPROG_PARAMETER_APPLIED && r->revision==UINT64_MAX) result=LIVEPROG_RUNTIME_REJECTED;
    else {
        LiveProgParameterResult applied=checked==LIVEPROG_PARAMETER_APPLIED ? LiveProgBankSetParameter(r->bank,slot,name,value) : checked;
        if(outcome) *outcome=applied;
        if(applied==LIVEPROG_PARAMETER_APPLIED) r->revision++;
        if(applied==LIVEPROG_PARAMETER_REJECTED) result=LIVEPROG_RUNTIME_REJECTED;
    }
    controlLeave(r);return result;
}
LiveProgRuntimeResult LiveProgRuntimeConfigure(LiveProgRuntime *r,const LiveProgRuntimeFormat *format,int force)
{
    if(!r || !validFormat(format)) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    int rateChanged=r->format.effectiveRate!=format->effectiveRate;
    int changed=rateChanged || r->format.frameCapacity!=format->frameCapacity || r->format.channels!=format->channels;
    if(changed || force) {
        if(r->revision==UINT64_MAX) result=LIVEPROG_RUNTIME_REJECTED;
        else {
            if(rateChanged || force) LiveProgBankRefreshRate(r->bank,format->effectiveRate,force);
            r->format=*format;r->revision++;
        }
    }
    controlLeave(r);return result;
}
#ifdef JDSP_TEST_HOOKS
LiveProgRuntimeResult LiveProgRuntimeSetProcessingStatsForTests(LiveProgRuntime *r,const LiveProgProcessingStats *stats)
{
    if(!r || !stats) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    r->processingStats=*stats;controlLeave(r);return LIVEPROG_RUNTIME_OK;
}
LiveProgRuntimeResult LiveProgRuntimeSetRevisionForTests(LiveProgRuntime *r,uint64_t revision)
{
    if(!r || !revision) return LIVEPROG_RUNTIME_INVALID;
    LiveProgRuntimeResult result=controlEnter(r);if(result!=LIVEPROG_RUNTIME_OK) return result;
    r->revision=revision;controlLeave(r);return LIVEPROG_RUNTIME_OK;
}
#endif
