#include "LiveprogLinuxAdapter.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
enum { ADAPTER_AUDIO=1,ADAPTER_CONTROL=2,ADAPTER_CLOSED=4 };
struct JDSP_LiveprogAdapter {
    LiveProgRuntime *runtime;
    LiveProgProcessingLease *lease;
    pthread_mutex_t control;
    atomic_uint admission;
    int configuredEnabled,frozen;
#ifdef JDSP_TEST_HOOKS
    void (*prepareBarrier)(int,void *);
    void *barrierData;
    void (*publishBarrier)(LiveProgRuntimeResult,void *);
    void *publishBarrierData;
    void (*releaseBarrier)(void *);
    void *releaseBarrierData;
#endif
};
static LiveProgRuntimeResult lock_control(JDSP_LiveprogAdapter *a) {
    if(!a)return LIVEPROG_RUNTIME_INVALID;
    return pthread_mutex_lock(&a->control)==0 ? LIVEPROG_RUNTIME_OK : LIVEPROG_RUNTIME_FAILED;
}
static int valid_block(const LiveProgAudioBlock *b) {
    if(!b || !b->left || !b->right || !b->frames || b->frames>b->writableFrames || b->writableFrames>SIZE_MAX/sizeof(float))return 0;
    uintptr_t l=(uintptr_t)b->left,r=(uintptr_t)b->right;size_t bytes=b->writableFrames*sizeof(float);
    if(l%_Alignof(float) || r%_Alignof(float) || bytes>UINTPTR_MAX-l || bytes>UINTPTR_MAX-r)return 0;
    return l+bytes<=r || r+bytes<=l;
}
static LiveProgRuntimeResult acquire(JDSP_LiveprogAdapter *a) {
    unsigned int expected=0;
    if(!atomic_compare_exchange_strong_explicit(&a->admission,&expected,ADAPTER_AUDIO,memory_order_acquire,memory_order_relaxed))
        return expected&ADAPTER_CLOSED ? LIVEPROG_RUNTIME_CLOSED : LIVEPROG_RUNTIME_BUSY;
    LiveProgRuntimeResult result=LiveProgRuntimeTryAcquire(a->runtime,a->lease);
    if(result!=LIVEPROG_RUNTIME_OK)atomic_fetch_and_explicit(&a->admission,~ADAPTER_AUDIO,memory_order_release);
    return result;
}
static LiveProgRuntimeResult release(JDSP_LiveprogAdapter *a) {
    LiveProgRuntimeResult result=LiveProgProcessingLeaseRelease(a->lease);
#ifdef JDSP_TEST_HOOKS
    if(result==LIVEPROG_RUNTIME_OK && a->releaseBarrier)a->releaseBarrier(a->releaseBarrierData);
#endif
    if(result==LIVEPROG_RUNTIME_OK)atomic_fetch_and_explicit(&a->admission,~ADAPTER_AUDIO,memory_order_release);
    return result;
}
JDSP_LiveprogAdapter *JDSP_LiveprogCreate(float rate,size_t capacity) {
    JDSP_LiveprogAdapter *a=calloc(1,sizeof(*a));if(!a)return NULL;
    atomic_init(&a->admission,0);
    if(pthread_mutex_init(&a->control,NULL)!=0){free(a);return NULL;}
    LiveProgRuntimeFormat format={rate,capacity,2};
    a->runtime=LiveProgRuntimeCreate(1,&format);a->lease=LiveProgProcessingLeaseCreate();
    if(!a->runtime || !a->lease){
        if(a->runtime){LiveProgRuntimeBeginClose(a->runtime);LiveProgRuntimeDestroy(&a->runtime);}
        LiveProgProcessingLeaseDestroy(&a->lease);pthread_mutex_destroy(&a->control);free(a);return NULL;
    }
    return a;
}
LiveProgRuntimeResult JDSP_LiveprogPrepare(JDSP_LiveprogAdapter *a,const char *source,LiveProgCandidate **candidate,LiveProgDiagnostic *diagnostic) {
    LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result;
#ifdef JDSP_TEST_HOOKS
    if(a->prepareBarrier)a->prepareBarrier(1,a->barrierData);
#endif
    result=LiveProgRuntimePrepareWithDiagnostic(a->runtime,0,source,candidate,diagnostic);
#ifdef JDSP_TEST_HOOKS
    if(a->prepareBarrier)a->prepareBarrier(2,a->barrierData);
#endif
    pthread_mutex_unlock(&a->control);return result;
}
static LiveProgRuntimeResult try_publish(JDSP_LiveprogAdapter *a,LiveProgCandidate **candidate,int configured) {
    if(!a)return LIVEPROG_RUNTIME_INVALID;
    int locked=pthread_mutex_trylock(&a->control);if(locked)return locked==EBUSY ? LIVEPROG_RUNTIME_BUSY : LIVEPROG_RUNTIME_FAILED;
    unsigned int expected=0;LiveProgRuntimeResult result;
    if(!atomic_compare_exchange_strong_explicit(&a->admission,&expected,ADAPTER_CONTROL,memory_order_acquire,memory_order_relaxed))
        result=expected&ADAPTER_CLOSED ? LIVEPROG_RUNTIME_CLOSED : LIVEPROG_RUNTIME_BUSY;
    else {
        LiveProgRuntimeInfo info;LiveProgSlotInfo slot;
        int accepted=configured<0 ? a->configuredEnabled:!!configured;
        int enabled=accepted && !a->frozen;
        if(!candidate || !*candidate)result=LIVEPROG_RUNTIME_INVALID;
        else if((result=LiveProgRuntimeGetInfo(a->runtime,&info))==LIVEPROG_RUNTIME_OK &&
                (result=LiveProgRuntimeGetSlotInfo(a->runtime,0,&slot))==LIVEPROG_RUNTIME_OK){
            uint64_t required=1u+(!!slot.enabled!=enabled);
            if(info.revision>UINT64_MAX-required)result=LIVEPROG_RUNTIME_REJECTED;
            else {
                result=LiveProgRuntimePublish(a->runtime,candidate);
                if(result==LIVEPROG_RUNTIME_OK)result=LiveProgRuntimeSetEnabled(a->runtime,0,enabled);
                if(result==LIVEPROG_RUNTIME_OK)a->configuredEnabled=accepted;
            }
        }
        atomic_fetch_and_explicit(&a->admission,~ADAPTER_CONTROL,memory_order_release);
    }
#ifdef JDSP_TEST_HOOKS
    void (*barrier)(LiveProgRuntimeResult,void *)=a->publishBarrier;void *data=a->publishBarrierData;
#endif
    pthread_mutex_unlock(&a->control);
#ifdef JDSP_TEST_HOOKS
    if(barrier)barrier(result,data);
#endif
    return result;
}
LiveProgRuntimeResult JDSP_LiveprogTryPublish(JDSP_LiveprogAdapter *a,LiveProgCandidate **c){return try_publish(a,c,-1);}
LiveProgRuntimeResult JDSP_LiveprogTryPublishConfigured(JDSP_LiveprogAdapter *a,LiveProgCandidate **c,int configured){return try_publish(a,c,!!configured);}
LiveProgRuntimeResult JDSP_LiveprogDiscard(JDSP_LiveprogAdapter *a,LiveProgCandidate **c) {
    LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result;
    result=LiveProgCandidateDiscard(c);pthread_mutex_unlock(&a->control);return result;
}
LiveProgAudioBlockResult JDSP_LiveprogProcess(JDSP_LiveprogAdapter *a,const LiveProgAudioBlock *block) {
    if(!a || !valid_block(block))return LIVEPROG_BLOCK_INVALID;
    if(acquire(a)!=LIVEPROG_RUNTIME_OK){
        memset(block->left,0,block->frames*sizeof(float));memset(block->right,0,block->frames*sizeof(float));return LIVEPROG_BLOCK_CAPACITY_SILENCED;
    }
    LiveProgAudioBlockResult result=LiveProgProcessingLeaseProcessBlock(a->lease,block,NULL);
    release(a);return result;
}
#define CONTROL_CALL(body) do { LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result; result=(body);pthread_mutex_unlock(&a->control);return result; } while(0)
static LiveProgRuntimeResult change_state(JDSP_LiveprogAdapter *a,int value,int freeze){
    LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result;
    int configured=freeze ? a->configuredEnabled:!!value;
    int frozen=freeze ? !!value:a->frozen;
    LiveProgSlotInfo slot;
    result=LiveProgRuntimeGetSlotInfo(a->runtime,0,&slot);
    if(result==LIVEPROG_RUNTIME_OK && slot.loaded)result=LiveProgRuntimeSetEnabled(a->runtime,0,configured && !frozen);
    if(result==LIVEPROG_RUNTIME_OK){a->configuredEnabled=configured;a->frozen=frozen;}
    pthread_mutex_unlock(&a->control);return result;
}
LiveProgRuntimeResult JDSP_LiveprogSetEnabled(JDSP_LiveprogAdapter *a,int enabled){return change_state(a,enabled,0);}
LiveProgRuntimeResult JDSP_LiveprogSetFrozen(JDSP_LiveprogAdapter *a,int frozen){return change_state(a,frozen,1);}
LiveProgRuntimeResult JDSP_LiveprogGetSlotInfo(JDSP_LiveprogAdapter *a,LiveProgSlotInfo *info){CONTROL_CALL(LiveProgRuntimeGetSlotInfo(a->runtime,0,info));}
LiveProgRuntimeResult JDSP_LiveprogSetParameter(JDSP_LiveprogAdapter *a,const char *name,float value,LiveProgParameterResult *outcome){CONTROL_CALL(LiveProgRuntimeSetParameter(a->runtime,0,name,value,outcome));}
LiveProgRuntimeResult JDSP_LiveprogGetVariable(JDSP_LiveprogAdapter *a,const char *name,float *value){CONTROL_CALL(LiveProgRuntimeGetVariable(a->runtime,0,name,value));}
LiveProgRuntimeResult JDSP_LiveprogCopyVariables(JDSP_LiveprogAdapter *a,LiveProgVariableSnapshot *entries,size_t capacity,size_t *required){CONTROL_CALL(LiveProgRuntimeCopyVariables(a->runtime,0,entries,capacity,required));}
LiveProgRuntimeResult JDSP_LiveprogConfigure(JDSP_LiveprogAdapter *a,const LiveProgRuntimeFormat *format,int force){CONTROL_CALL(LiveProgRuntimeConfigure(a->runtime,format,force));}
LiveProgRuntimeResult JDSP_LiveprogGetInfo(JDSP_LiveprogAdapter *a,LiveProgRuntimeInfo *info){CONTROL_CALL(LiveProgRuntimeGetInfo(a->runtime,info));}
LiveProgRuntimeResult JDSP_LiveprogGetStats(JDSP_LiveprogAdapter *a,LiveProgProcessingStats *stats){CONTROL_CALL(LiveProgRuntimeGetProcessingStats(a->runtime,stats));}
LiveProgRuntimeResult JDSP_LiveprogReclaim(JDSP_LiveprogAdapter *a,size_t *count){CONTROL_CALL(LiveProgRuntimeReclaim(a->runtime,count));}
LiveProgRuntimeResult JDSP_LiveprogBeginClose(JDSP_LiveprogAdapter *a){
    LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result;
    atomic_fetch_or_explicit(&a->admission,ADAPTER_CLOSED,memory_order_acq_rel);
    result=LiveProgRuntimeBeginClose(a->runtime);pthread_mutex_unlock(&a->control);return result;
}
LiveProgRuntimeResult JDSP_LiveprogDestroy(JDSP_LiveprogAdapter **out){
    if(!out || !*out)return LIVEPROG_RUNTIME_OK;
    JDSP_LiveprogAdapter *a=*out;LiveProgRuntimeResult result=lock_control(a);if(result!=LIVEPROG_RUNTIME_OK)return result;
    /* Core release precedes the callback's final facade admission access.
     * Storage remains owned until that last access has completed. */
    if(atomic_load_explicit(&a->admission,memory_order_acquire)&ADAPTER_AUDIO){
        pthread_mutex_unlock(&a->control);return LIVEPROG_RUNTIME_BUSY;
    }
    result=LiveProgRuntimeDestroy(&a->runtime);
    if(result==LIVEPROG_RUNTIME_OK)LiveProgProcessingLeaseDestroy(&a->lease);
    pthread_mutex_unlock(&a->control);
    if(result==LIVEPROG_RUNTIME_OK){pthread_mutex_destroy(&a->control);free(a);*out=NULL;}
    return result;
}
#ifdef JDSP_TEST_HOOKS
LiveProgRuntimeResult JDSP_LiveprogAcquireForTests(JDSP_LiveprogAdapter *a){return a ? acquire(a) : LIVEPROG_RUNTIME_INVALID;}
LiveProgRuntimeResult JDSP_LiveprogReleaseForTests(JDSP_LiveprogAdapter *a){return a ? release(a) : LIVEPROG_RUNTIME_INVALID;}
LiveProgRuntimeResult JDSP_LiveprogSetRevisionForTests(JDSP_LiveprogAdapter *a,uint64_t revision){CONTROL_CALL(LiveProgRuntimeSetRevisionForTests(a->runtime,revision));}
void JDSP_LiveprogSetPublishBarrierForTests(JDSP_LiveprogAdapter *a,void (*barrier)(LiveProgRuntimeResult,void *),void *data){
    if(lock_control(a)!=LIVEPROG_RUNTIME_OK)return;a->publishBarrier=barrier;a->publishBarrierData=data;pthread_mutex_unlock(&a->control);
}
void JDSP_LiveprogSetReleaseBarrierForTests(JDSP_LiveprogAdapter *a,void (*barrier)(void *),void *data){
    if(lock_control(a)!=LIVEPROG_RUNTIME_OK)return;a->releaseBarrier=barrier;a->releaseBarrierData=data;pthread_mutex_unlock(&a->control);
}
void JDSP_LiveprogSetPrepareBarrierForTests(JDSP_LiveprogAdapter *a,void (*barrier)(int,void *),void *data){
    if(lock_control(a)!=LIVEPROG_RUNTIME_OK)return;a->prepareBarrier=barrier;a->barrierData=data;pthread_mutex_unlock(&a->control);
}
#endif

/* Legacy native entry points are control/setup conveniences. The production
 * host prepares/publishes asynchronously through LiveprogControl instead. */
#include "jdsp_header.h"
#include <stdio.h>
void LiveProgConstructor(JamesDSPLib *d){
    if(!d->liveprogAdapter)d->liveprogAdapter=JDSP_LiveprogCreate(d->fs,d->workChannelCapacity);
}
void LiveProgDestructor(JamesDSPLib *d){
    if(!d->liveprogAdapter)return;
    processing_pause(d);
    JDSP_LiveprogBeginClose(d->liveprogAdapter);
    JDSP_LiveprogDestroy(&d->liveprogAdapter);
    processing_resume(d);
}
static int offline_result(LiveProgRuntimeResult result,const LiveProgDiagnostic *diagnostic){
    if(result==LIVEPROG_RUNTIME_OK)return 1;
    if(result==LIVEPROG_RUNTIME_BUSY)return JDSP_LIVEPROG_OFFLINE_BUSY;
    if(result==LIVEPROG_RUNTIME_STALE)return JDSP_LIVEPROG_OFFLINE_STALE;
    if(result==LIVEPROG_RUNTIME_CLOSED)return JDSP_LIVEPROG_OFFLINE_CLOSED;
    return diagnostic->loadResult<0 ? diagnostic->loadResult:LIVEPROG_LOAD_INVALID_ARGUMENT;
}
int LiveProgStringParser(JamesDSPLib *d,char *source,char *error,size_t capacity){
    LiveProgCandidate *candidate=NULL;LiveProgDiagnostic diagnostic={0};
    LiveProgRuntimeResult result=JDSP_LiveprogPrepare(d->liveprogAdapter,source,&candidate,&diagnostic);
    if(result==LIVEPROG_RUNTIME_OK)result=JDSP_LiveprogTryPublish(d->liveprogAdapter,&candidate);
    if(candidate)JDSP_LiveprogDiscard(d->liveprogAdapter,&candidate);
    JDSP_LiveprogReclaim(d->liveprogAdapter,NULL);
    if(error && capacity){
        if(diagnostic.message[0])snprintf(error,capacity,"%s",diagnostic.message);
        else if(result!=LIVEPROG_RUNTIME_OK)snprintf(error,capacity,"LiveProg runtime operation returned %d",result);
        else error[0]='\0';
    }
    return offline_result(result,&diagnostic);
}
int LiveProgSetVariable(JamesDSPLib *d,const char *name,float value){
    LiveProgParameterResult outcome=LIVEPROG_PARAMETER_REJECTED;
    return JDSP_LiveprogSetParameter(d->liveprogAdapter,name,value,&outcome)==LIVEPROG_RUNTIME_OK && outcome==LIVEPROG_PARAMETER_APPLIED;
}
void LiveProgEnable(JamesDSPLib *d){JDSP_LiveprogSetEnabled(d->liveprogAdapter,1);}
void LiveProgDisable(JamesDSPLib *d){JDSP_LiveprogSetEnabled(d->liveprogAdapter,0);}
void LiveProgRefreshSampleRatePaused(JamesDSPLib *d,float rate){
    LiveProgRuntimeFormat format={rate,d->workChannelCapacity,2};JDSP_LiveprogConfigure(d->liveprogAdapter,&format,0);
}
void LiveProgRefreshSampleRate(JamesDSPLib *d,float rate){LiveProgRefreshSampleRatePaused(d,rate);}
