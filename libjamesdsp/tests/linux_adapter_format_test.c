#include "jdsp_header.h"
#include "LiveprogLinuxAdapter.h"
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
extern void JamesDSPProcess(JamesDSPLib *,size_t);
extern void JamesDSPProcessCheckBenchmarkReady(JamesDSPLib *,size_t);
#define CHECK(c) do { if(!(c)){fprintf(stderr,"check failed: %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);} } while(0)
static float variable(JamesDSPLib *d,const char *n){float v=-99;CHECK(JDSP_LiveprogGetVariable(d->liveprogAdapter,n,&v)==LIVEPROG_RUNTIME_OK);return v;}
static LiveProgRuntimeInfo info(JamesDSPLib *d){LiveProgRuntimeInfo i;CHECK(JDSP_LiveprogGetInfo(d->liveprogAdapter,&i)==LIVEPROG_RUNTIME_OK);return i;}
static void coherent(JamesDSPLib *d,float fs){LiveProgRuntimeInfo i=info(d);CHECK(i.format.effectiveRate==fs && d->fs==fs);CHECK(i.format.channels==2);CHECK(i.format.frameCapacity==d->workChannelCapacity);CHECK(d->workChannelCapacity==(size_t)(d->tmpBuffer[1]-d->tmpBuffer[0]));}
static void adapter_audio(JamesDSPLib *d,size_t n,float gain){for(size_t k=0;k<n;k++){d->tmpBuffer[0][k]=1;d->tmpBuffer[1][k]=-1;}LiveProgAudioBlock b={d->tmpBuffer[0],d->tmpBuffer[1],n,d->workChannelCapacity};CHECK(JDSP_LiveprogProcess(d->liveprogAdapter,&b)==LIVEPROG_BLOCK_PROCESSED);for(size_t k=0;k<n;k++)CHECK(fabsf(d->tmpBuffer[0][k]-gain)<1e-6f);}
static void backend_audio(JamesDSPLib *d,size_t n){float *in=calloc(n,sizeof(float)),*out=calloc(n,sizeof(float)),*other=calloc(n,sizeof(float));CHECK(in && out && other);in[0]=.25;d->processFloatDeinterleaved(d,in,in,out,other,n);for(size_t k=0;k<n;k++)CHECK(isfinite(out[k]) && isfinite(other[k]));free(in);free(out);free(other);}
#ifdef JDSP_TEST_HOOKS
static pthread_barrier_t entered,leave_callback;
static void processing_barrier(JamesDSPLib *d,void *data){CHECK(data==d);pthread_barrier_wait(&entered);pthread_barrier_wait(&leave_callback);}
static void *callback_thread(void *p){backend_audio(p,128);return NULL;}
static void *rate_thread(void *p){JamesDSPSetSampleRate(p,44100,0);return NULL;}
#endif
int main(int argc,char **argv){
 if(argc==2 && strcmp(argv[1],"--intentional-failure")==0)CHECK(0);
 JamesDSPGlobalMemoryAllocation();JamesDSPLib *d=calloc(1,sizeof(*d));CHECK(d);JamesDSPInit(d,128,48000);CHECK(d->liveprogAdapter);coherent(d,48000);CHECK(d->workChannelCapacity==130);
 CHECK(JDSP_LiveprogSetEnabled(d->liveprogAdapter,1)==LIVEPROG_RUNTIME_OK);LiveProgCandidate *candidate=NULL;LiveProgDiagnostic diagnostic;
 CHECK(JDSP_LiveprogPrepare(d->liveprogAdapter,"@init\nupdates+=1;history=0;gain=.5;\n@slider\ncoefficient=gain*srate/48000;\n@sample\nhistory+=1;spl0*=coefficient;\n",&candidate,&diagnostic)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogTryPublish(d->liveprogAdapter,&candidate)==LIVEPROG_RUNTIME_OK);
 adapter_audio(d,7,.5);CHECK(variable(d,"history")==7);CHECK(variable(d,"updates")==1);
 LiveProgParameterResult outcome;CHECK(JDSP_LiveprogSetParameter(d->liveprogAdapter,"gain",.25,&outcome)==LIVEPROG_RUNTIME_OK);CHECK(outcome==LIVEPROG_PARAMETER_APPLIED);
 JamesDSPReallocateBlock(d,257);coherent(d,48000);CHECK(variable(d,"history")==7);CHECK(variable(d,"updates")==1);adapter_audio(d,1,.25);CHECK(variable(d,"history")==8);
 JamesDSPSetSampleRate(d,44100,0);coherent(d,44100);CHECK(variable(d,"history")==0);CHECK(variable(d,"updates")==2);CHECK(variable(d,"gain")==.25f);adapter_audio(d,1,.2296875);
 JamesDSPSetSampleRate(d,44100,1);coherent(d,44100);CHECK(variable(d,"history")==0);CHECK(variable(d,"updates")==3);
 float *old=d->tmpBuffer[0];LiveProgRuntimeInfo before=info(d);size_t oldMax=d->blockSizeMax;
 const float invalid[]={0,NAN,INFINITY,7999,192001};for(size_t k=0;k<5;k++){JamesDSPSetSampleRate(d,invalid[k],0);CHECK(d->tmpBuffer[0]==old && d->trueSampleRate==44100);CHECK(info(d).revision==before.revision);}
 JamesDSPReallocateBlock(d,0);JamesDSPReallocateBlock(d,SIZE_MAX);CHECK(d->tmpBuffer[0]==old && d->blockSizeMax==oldMax);CHECK(info(d).revision==before.revision);
#ifdef JDSP_TEST_HOOKS
 JamesDSPSetBufferAllocationFailureForTests(1);JamesDSPSetSampleRate(d,8000,0);CHECK(d->tmpBuffer[0]==old && d->trueSampleRate==44100 && d->fs==44100);CHECK(info(d).revision==before.revision);
 JamesDSPSetBufferAllocationFailureForTests(1);JamesDSPReallocateBlock(d,4096);CHECK(d->tmpBuffer[0]==old && d->blockSizeMax==oldMax);CHECK(info(d).revision==before.revision);
 CHECK(JDSP_LiveprogSetRevisionForTests(d->liveprogAdapter,UINT64_MAX)==LIVEPROG_RUNTIME_OK);before=info(d);
 float *decimator=d->asrc[0].polyphaseDecimator.pfb;JamesDSPSetSampleRate(d,8000,0);CHECK(d->tmpBuffer[0]==old && d->trueSampleRate==44100 && d->fs==44100);CHECK(d->asrc[0].polyphaseDecimator.pfb==decimator);CHECK(info(d).revision==before.revision);CHECK(variable(d,"updates")==3);
 JamesDSPReallocateBlock(d,4096);CHECK(d->tmpBuffer[0]==old && d->blockSizeMax==oldMax);CHECK(info(d).revision==before.revision);backend_audio(d,128);
 CHECK(JDSP_LiveprogSetRevisionForTests(d->liveprogAdapter,50)==LIVEPROG_RUNTIME_OK);
#endif
 const float rates[]={8000,16000,22050,32000,44100,48000,88200,96000,192000};const float fs[]={48000,48000,44100,48000,44100,48000,44100,48000,48000};const size_t frames[]={1,63,128,257,1024,4096};
 for(size_t k=0;k<9;k++){
  JamesDSPSetSampleRate(d,rates[k],0);CHECK(d->trueSampleRate==rates[k]);
  for(size_t j=0;j<6;j++){JamesDSPReallocateBlock(d,frames[j]);coherent(d,fs[k]);CHECK(d->blockSizeMax==frames[j]);adapter_audio(d,d->workChannelCapacity,.25f*fs[k]/48000.0f);backend_audio(d,frames[j]);}
 }
 JamesDSPSetSampleRate(d,8000,0);JamesDSPReallocateBlock(d,128);CHECK(d->workChannelCapacity==769);coherent(d,48000);
#ifdef JDSP_TEST_HOOKS
 JamesDSPSetSampleRate(d,48000,0);old=d->tmpBuffer[0];pthread_barrier_init(&entered,NULL,2);pthread_barrier_init(&leave_callback,NULL,2);JamesDSPSetProcessingBarrierForTests(processing_barrier,d);
 pthread_t callback,rate;CHECK(pthread_create(&callback,NULL,callback_thread,d)==0);pthread_barrier_wait(&entered);CHECK(pthread_create(&rate,NULL,rate_thread,d)==0);
 struct timespec start,now;clock_gettime(CLOCK_MONOTONIC,&start);
 while(!__atomic_load_n(&d->processingPaused,__ATOMIC_SEQ_CST)){clock_gettime(CLOCK_MONOTONIC,&now);CHECK(now.tv_sec-start.tv_sec<3);sched_yield();}
 CHECK(d->tmpBuffer[0]==old && d->trueSampleRate==48000);CHECK(__atomic_load_n(&d->processingReaders,__ATOMIC_SEQ_CST)==1);
 pthread_barrier_wait(&leave_callback);CHECK(pthread_join(callback,NULL)==0);CHECK(pthread_join(rate,NULL)==0);JamesDSPSetProcessingBarrierForTests(NULL,NULL);coherent(d,44100);pthread_barrier_destroy(&entered);pthread_barrier_destroy(&leave_callback);
#endif
 /* The engine must execute the attached shared slot at its LiveProg chain position. */
 JamesDSPSetSampleRate(d,48000,0);
 CHECK(JDSP_LiveprogPrepare(d->liveprogAdapter,"@sample\nspl0*=.25;spl1*=.5;\n",&candidate,&diagnostic)==LIVEPROG_RUNTIME_OK);
 CHECK(JDSP_LiveprogTryPublish(d->liveprogAdapter,&candidate)==LIVEPROG_RUNTIME_OK);
 d->tmpBuffer[0][0]=1;d->tmpBuffer[1][0]=1;JamesDSPProcess(d,1);CHECK(d->tmpBuffer[0][0]==.25f && d->tmpBuffer[1][0]==.5f);
 d->tmpBuffer[0][0]=1;d->tmpBuffer[1][0]=1;JamesDSPProcessCheckBenchmarkReady(d,1);CHECK(d->tmpBuffer[0][0]==.25f && d->tmpBuffer[1][0]==.5f);
 JamesDSPFree(d);free(d);JamesDSPGlobalMemoryDeallocation();puts("Linux engine/runtime format transactions passed");return 0;
}
