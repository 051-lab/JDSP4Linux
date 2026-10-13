/* Real facade behavior; explicit checks remain active under NDEBUG. */
#include "LiveprogLinuxAdapter.h"
#include "EELStdOutExtension.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"check failed: %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1); } } while(0)
static _Thread_local int track;
static _Thread_local size_t allocations,frees,locks;
static int fail_calloc;
void *__real_malloc(size_t); void *__real_calloc(size_t,size_t); void *__real_realloc(void *,size_t);void __real_free(void *);
int __real_pthread_mutex_lock(pthread_mutex_t *);
void *__wrap_malloc(size_t n){if(track)allocations++;return __real_malloc(n);}
void *__wrap_calloc(size_t n,size_t z){if(track)allocations++;if(fail_calloc && --fail_calloc==0)return NULL;return __real_calloc(n,z);}
void *__wrap_realloc(void *p,size_t n){if(track)allocations++;return __real_realloc(p,n);}
void __wrap_free(void *p){if(track)frees++;__real_free(p);}
int __wrap_pthread_mutex_lock(pthread_mutex_t *m){if(track)locks++;return __real_pthread_mutex_lock(m);}
static char output[128];
static void capture(const char *s,void *p){CHECK(p==output);CHECK(strlen(s)+strlen(output)<sizeof(output));strcat(output,s);}
static void publish(JDSP_LiveprogAdapter *a,const char *s){LiveProgCandidate *c=NULL;LiveProgDiagnostic d;CHECK(JDSP_LiveprogPrepare(a,s,&c,&d)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogTryPublish(a,&c)==LIVEPROG_RUNTIME_OK);CHECK(!c);}
static void fill(float *l,float *r,size_t n){for(size_t i=0;i<n;i++){l[i]=1;r[i]=-1;}}
static LiveProgAudioBlockResult process(JDSP_LiveprogAdapter *a,float *l,float *r,size_t n,size_t writable){LiveProgAudioBlock b={l,r,n,writable};track=1;LiveProgAudioBlockResult result=JDSP_LiveprogProcess(a,&b);track=0;CHECK(allocations==0 && frees==0 && locks==0);return result;}
#ifdef JDSP_TEST_HOOKS
static pthread_barrier_t entered,release_prepare;
static pthread_barrier_t release_entered,finish_release;
static void release_barrier(void *p){CHECK(p==&release_entered);pthread_barrier_wait(&release_entered);pthread_barrier_wait(&finish_release);}
static void *audio_release_thread(void *p){
 float left[2]={1,77},right[2]={1,88};LiveProgAudioBlock block={left,right,1,2};
 CHECK(JDSP_LiveprogProcess(p,&block)==LIVEPROG_BLOCK_PROCESSED);CHECK(left[0]==.5f && left[1]==77);return NULL;
}

static void barrier(int phase,void *p){CHECK(p==&entered);if(phase==1){pthread_barrier_wait(&entered);pthread_barrier_wait(&release_prepare);}}
static void *prepare_thread(void *p){LiveProgCandidate *c=NULL;LiveProgDiagnostic d;CHECK(JDSP_LiveprogPrepare(p,"@sample\nspl0*=2;",&c,&d)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogDiscard(p,&c)==LIVEPROG_RUNTIME_OK);return NULL;}
#endif
int main(int argc,char **argv){
 if(argc==2 && strcmp(argv[1],"--intentional-failure")==0)CHECK(0);
 CHECK(!JDSP_LiveprogCreate(NAN,128));CHECK(!JDSP_LiveprogCreate(48000,0));
 for(int i=1;i<=3;i++){fail_calloc=i;CHECK(!JDSP_LiveprogCreate(48000,128));fail_calloc=0;}
 JDSP_LiveprogAdapter *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 LiveProgRuntimeInfo info;CHECK(JDSP_LiveprogGetInfo(a,&info)==LIVEPROG_RUNTIME_OK);CHECK(info.slotCount==1 && info.format.channels==2 && info.format.frameCapacity==128);
 float l[160],r[160];fill(l,r,160);CHECK(process(a,l,r,1,160)==LIVEPROG_BLOCK_BYPASSED);CHECK(l[0]==1 && r[0]==-1);
 setStdOutHandler(capture,output);
 publish(a,"@init\nhistory=0;gain=.5;printf(\"adapter-ok\\n\");\n@slider\ncoefficient=gain;\n@block\nblocks+=1;\n@sample\nhistory+=1;spl0*=coefficient;spl1=history;\n");
 CHECK(strcmp(output,"adapter-ok\n")==0);setStdOutHandler(NULL,NULL);
 CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);
 const size_t frames[]={1,2,7,32,77};size_t history=0;
 for(size_t j=0;j<5;j++){fill(l,r,160);CHECK(process(a,l,r,frames[j],160)==LIVEPROG_BLOCK_PROCESSED);for(size_t i=0;i<frames[j];i++){CHECK(l[i]==.5f);CHECK(r[i]==(float)++history);}CHECK(l[frames[j]]==1 && r[frames[j]]==-1);}CHECK(history==119);
 LiveProgRuntimeFormat f={48000,140,2};CHECK(JDSP_LiveprogConfigure(a,&f,0)==LIVEPROG_RUNTIME_OK);fill(l,r,160);CHECK(process(a,l,r,1,160)==LIVEPROG_BLOCK_PROCESSED);CHECK(r[0]==120);
 fill(l,r,160);CHECK(process(a,l,r,141,160)==LIVEPROG_BLOCK_CAPACITY_SILENCED);for(size_t i=0;i<141;i++)CHECK(l[i]==0 && r[i]==0);CHECK(l[141]==1 && r[141]==-1);
 LiveProgAudioBlock bad={l,l,2,160};fill(l,r,160);CHECK(JDSP_LiveprogProcess(a,&bad)==LIVEPROG_BLOCK_INVALID);CHECK(l[0]==1);bad=(LiveProgAudioBlock){l,r,161,160};CHECK(JDSP_LiveprogProcess(a,&bad)==LIVEPROG_BLOCK_INVALID);CHECK(l[0]==1);
 CHECK(JDSP_LiveprogSetEnabled(a,0)==LIVEPROG_RUNTIME_OK);fill(l,r,160);CHECK(process(a,l,r,2,160)==LIVEPROG_BLOCK_BYPASSED);CHECK(l[0]==1 && r[0]==-1);
 CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);publish(a,"@sample\nspl0=1/0;spl1=0/0;\n");fill(l,r,160);CHECK(process(a,l,r,2,160)==LIVEPROG_BLOCK_PROCESSED);CHECK(l[0]==0 && r[0]==0);
 LiveProgProcessingStats stats;CHECK(JDSP_LiveprogGetStats(a,&stats)==LIVEPROG_RUNTIME_OK);CHECK(stats.nonfiniteSampleCount==4 && stats.overflowBlockCount==1);
#ifdef JDSP_TEST_HOOKS
 CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);fill(l,r,160);CHECK(process(a,l,r,7,160)==LIVEPROG_BLOCK_CAPACITY_SILENCED);for(size_t i=0;i<7;i++)CHECK(l[i]==0 && r[i]==0);CHECK(l[7]==1);
 LiveProgCandidate *pending=NULL;LiveProgDiagnostic diagnostic;CHECK(JDSP_LiveprogPrepare(a,"@sample\nspl0=1;",&pending,&diagnostic)==LIVEPROG_RUNTIME_BUSY);CHECK(!pending);
 CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);
 CHECK(JDSP_LiveprogPrepare(a,"@sample\nspl0=1;",&pending,&diagnostic)==LIVEPROG_RUNTIME_OK);
 pthread_barrier_init(&entered,NULL,2);pthread_barrier_init(&release_prepare,NULL,2);JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&entered);pthread_t thread;CHECK(pthread_create(&thread,NULL,prepare_thread,a)==0);pthread_barrier_wait(&entered);
 CHECK(JDSP_LiveprogTryPublish(a,&pending)==LIVEPROG_RUNTIME_BUSY);CHECK(pending);fill(l,r,160);CHECK(process(a,l,r,1,160)==LIVEPROG_BLOCK_PROCESSED);
 pthread_barrier_wait(&release_prepare);CHECK(pthread_join(thread,NULL)==0);JDSP_LiveprogSetPrepareBarrierForTests(a,NULL,NULL);CHECK(JDSP_LiveprogDiscard(a,&pending)==LIVEPROG_RUNTIME_OK);pthread_barrier_destroy(&entered);pthread_barrier_destroy(&release_prepare);
 CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogBeginClose(a)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_BUSY);CHECK(a);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);
#else
 CHECK(JDSP_LiveprogBeginClose(a)==LIVEPROG_RUNTIME_OK);
#endif
 size_t reclaimed=0;CHECK(JDSP_LiveprogReclaim(a,&reclaimed)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_OK);CHECK(!a);
#ifdef JDSP_TEST_HOOKS
 /* Core lease release is not yet the facade's final storage access. */
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);publish(a,"@sample\nspl0*=.5;\n");CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);
 pthread_barrier_init(&release_entered,NULL,2);pthread_barrier_init(&finish_release,NULL,2);
 JDSP_LiveprogSetReleaseBarrierForTests(a,release_barrier,&release_entered);
 pthread_t audio_thread;CHECK(pthread_create(&audio_thread,NULL,audio_release_thread,a)==0);pthread_barrier_wait(&release_entered);
 CHECK(JDSP_LiveprogBeginClose(a)==LIVEPROG_RUNTIME_OK);JDSP_LiveprogAdapter *closing=a;
 CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_BUSY);CHECK(a==closing);
 pthread_barrier_wait(&finish_release);CHECK(pthread_join(audio_thread,NULL)==0);
 CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_OK);CHECK(!a);
 pthread_barrier_destroy(&release_entered);pthread_barrier_destroy(&finish_release);
#endif
 /* Positive controls ensure linker allocation/lock probes are active. */
 track=1;void *p=__wrap_malloc(7);__wrap_free(p);pthread_mutex_t m=PTHREAD_MUTEX_INITIALIZER;__wrap_pthread_mutex_lock(&m);pthread_mutex_unlock(&m);track=0;CHECK(allocations==1 && frees==1 && locks==1);pthread_mutex_destroy(&m);
 puts("Linux adapter audio/lifetime behavior passed");return 0;
}
