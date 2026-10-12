#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include "jdsp_header.h"
#include "LiveprogLinuxAdapter.h"
typedef struct { JamesDSPLib *d;char *source;int result; } Reload;
static pthread_barrier_t entered,leavePrepare,publicationEntered,leavePublication;
static atomic_int holdPrepare,holdPhase,holdPublication,active,maximum;
static void prepareBarrier(int phase,void *unused){
 (void)unused;
 if(phase==1){int n=atomic_fetch_add(&active,1)+1;if(n>atomic_load(&maximum))atomic_store(&maximum,n);}
 if(phase==atomic_load(&holdPhase) && atomic_exchange(&holdPrepare,0)){pthread_barrier_wait(&entered);pthread_barrier_wait(&leavePrepare);}
 if(phase==2)atomic_fetch_sub(&active,1);
}
static void publishBarrier(LiveProgRuntimeResult result,void *unused){(void)unused;if(result==LIVEPROG_RUNTIME_BUSY && atomic_exchange(&holdPublication,0)){pthread_barrier_wait(&publicationEntered);pthread_barrier_wait(&leavePublication);}}
static void *reload(void *p){Reload *r=p;char error[256];r->result=LiveProgStringParser(r->d,r->source,error,sizeof(error));return NULL;}
static void audio(JamesDSPLib *d,float expected){for(int i=0;i<64;i++){d->tmpBuffer[0][i]=1;d->tmpBuffer[1][i]=1;}struct timespec start,end;clock_gettime(CLOCK_MONOTONIC,&start);LiveProgProcess(d,64);clock_gettime(CLOCK_MONOTONIC,&end);long ms=(end.tv_sec-start.tv_sec)*1000+(end.tv_nsec-start.tv_nsec)/1000000;assert(ms<100);assert(d->tmpBuffer[0][0]==expected && d->tmpBuffer[1][0]==expected);}
static int offlineOutcome(int r){return r==1 || r==JDSP_LIVEPROG_OFFLINE_BUSY || r==JDSP_LIVEPROG_OFFLINE_STALE;}
int main(void){
 JamesDSPGlobalMemoryAllocation();JamesDSPLib d={0};JamesDSPInit(&d,64,48000);
 char first[]="@init\ngain=2;\n@sample\nspl0*=gain;spl1*=gain;\n",second[]="@init\ngain=3;\n@sample\nspl0*=gain;spl1*=gain;\n",parallel[]="@init\ngain=5;\n@sample\nspl0*=gain;spl1*=gain;\n";char error[256];
 assert(LiveProgStringParser(&d,first,error,sizeof(error))==1);LiveProgEnable(&d);
 pthread_barrier_init(&entered,NULL,2);pthread_barrier_init(&leavePrepare,NULL,2);pthread_barrier_init(&publicationEntered,NULL,2);pthread_barrier_init(&leavePublication,NULL,2);
 JDSP_LiveprogSetPrepareBarrierForTests(d.liveprogAdapter,prepareBarrier,NULL);
 atomic_store(&holdPhase,1);atomic_store(&holdPrepare,1);Reload a={&d,second,0},b={&d,parallel,0};pthread_t ta,tb;
 assert(pthread_create(&ta,NULL,reload,&a)==0);pthread_barrier_wait(&entered);
 for(int i=0;i<64;i++){audio(&d,2);}
 assert(pthread_create(&tb,NULL,reload,&b)==0);pthread_barrier_wait(&leavePrepare);
 assert(pthread_join(ta,NULL)==0 && pthread_join(tb,NULL)==0);assert(offlineOutcome(a.result) && offlineOutcome(b.result));assert(atomic_load(&maximum)==1 && atomic_load(&active)==0);
 assert(LiveProgStringParser(&d,parallel,error,sizeof(error))==1);audio(&d,5);
 /* Offline parser is one attempt: held processing admission returns BUSY and
  * discards its candidate even when a format transition follows preparation. */
 atomic_store(&holdPhase,2);atomic_store(&holdPrepare,1);atomic_store(&holdPublication,1);JDSP_LiveprogSetPublishBarrierForTests(d.liveprogAdapter,publishBarrier,NULL);
 a=(Reload){&d,second,0};assert(pthread_create(&ta,NULL,reload,&a)==0);pthread_barrier_wait(&entered);assert(JDSP_LiveprogAcquireForTests(d.liveprogAdapter)==LIVEPROG_RUNTIME_OK);pthread_barrier_wait(&leavePrepare);pthread_barrier_wait(&publicationEntered);
 assert(JDSP_LiveprogReleaseForTests(d.liveprogAdapter)==LIVEPROG_RUNTIME_OK);JamesDSPSetSampleRate(&d,44100,0);pthread_barrier_wait(&leavePublication);assert(pthread_join(ta,NULL)==0);assert(a.result==JDSP_LIVEPROG_OFFLINE_BUSY);audio(&d,5);
 JDSP_LiveprogSetPrepareBarrierForTests(d.liveprogAdapter,NULL,NULL);JDSP_LiveprogSetPublishBarrierForTests(d.liveprogAdapter,NULL,NULL);
 pthread_barrier_destroy(&entered);pthread_barrier_destroy(&leavePrepare);pthread_barrier_destroy(&publicationEntered);pthread_barrier_destroy(&leavePublication);
 JamesDSPFree(&d);JamesDSPGlobalMemoryDeallocation();puts("Serialized preparation/bounded callback/offline BUSY passed");return 0;
}
