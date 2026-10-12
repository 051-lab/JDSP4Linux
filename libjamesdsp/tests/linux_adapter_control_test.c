#include "LiveprogLinuxAdapter.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(c) do { if(!(c)){fprintf(stderr,"check failed: %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);} } while(0)
static const char *source="@init\ngain=.5;history=0;\n@slider\ncoefficient=gain*srate/48000;\n@sample\nhistory+=1;spl0*=coefficient;spl1=history;\n";
static void publish(JDSP_LiveprogAdapter *a,const char *s){LiveProgCandidate *c=NULL;LiveProgDiagnostic d;CHECK(JDSP_LiveprogPrepare(a,s,&c,&d)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogTryPublish(a,&c)==LIVEPROG_RUNTIME_OK);CHECK(!c);}
static float variable(JDSP_LiveprogAdapter *a,const char *name){float f=-99;CHECK(JDSP_LiveprogGetVariable(a,name,&f)==LIVEPROG_RUNTIME_OK);return f;}
static void audio(JDSP_LiveprogAdapter *a,float gain,float history,int processed){float l[8],r[8];for(int i=0;i<8;i++){l[i]=1;r[i]=-1;}LiveProgAudioBlock b={l,r,1,8};CHECK(JDSP_LiveprogProcess(a,&b)==(processed ? LIVEPROG_BLOCK_PROCESSED:LIVEPROG_BLOCK_BYPASSED));CHECK(fabsf(l[0]-gain)<1e-6f);CHECK(r[0]==history);CHECK(l[1]==1 && r[1]==-1);}
int main(int argc,char **argv){
 if(argc==2 && strcmp(argv[1],"--intentional-failure")==0)CHECK(0);
 JDSP_LiveprogAdapter *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);publish(a,source);audio(a,.5,1,1);
 LiveProgParameterResult outcome=LIVEPROG_PARAMETER_RELOAD_REQUIRED;
 CHECK(JDSP_LiveprogSetParameter(a,"gain",.25,&outcome)==LIVEPROG_RUNTIME_OK);CHECK(outcome==LIVEPROG_PARAMETER_APPLIED);audio(a,.25,2,1);
 LiveProgRuntimeFormat format={44100,128,2};CHECK(JDSP_LiveprogConfigure(a,&format,0)==LIVEPROG_RUNTIME_OK);CHECK(variable(a,"gain")==.25f);CHECK(variable(a,"history")==0);audio(a,.2296875,1,1);
 size_t count=0;CHECK(JDSP_LiveprogCopyVariables(a,NULL,0,&count)==LIVEPROG_RUNTIME_OK);CHECK(count>4);
 for(int i=0;i<3;i++){
  const char *name=i==0 ? "unknown":i==1 ? "bad-name":"gain";float value=i==2 ? NAN:1;
  CHECK(JDSP_LiveprogSetParameter(a,name,value,&outcome)==LIVEPROG_RUNTIME_REJECTED);CHECK(outcome==LIVEPROG_PARAMETER_REJECTED);
 }
 size_t after=0;CHECK(JDSP_LiveprogCopyVariables(a,NULL,0,&after)==LIVEPROG_RUNTIME_OK);CHECK(after==count);float sentinel=99;CHECK(JDSP_LiveprogGetVariable(a,"unknown",&sentinel)==LIVEPROG_RUNTIME_REJECTED);CHECK(sentinel==99);
 CHECK(JDSP_LiveprogSetFrozen(a,1)==LIVEPROG_RUNTIME_OK);audio(a,1,-1,0);CHECK(variable(a,"history")==1);
 publish(a,source);audio(a,1,-1,0);CHECK(JDSP_LiveprogSetFrozen(a,0)==LIVEPROG_RUNTIME_OK);audio(a,.459375,1,1);
 CHECK(JDSP_LiveprogSetEnabled(a,0)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogSetFrozen(a,1)==LIVEPROG_RUNTIME_OK);publish(a,source);CHECK(JDSP_LiveprogSetFrozen(a,0)==LIVEPROG_RUNTIME_OK);audio(a,1,-1,0);
 CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);audio(a,.459375,1,1);
 LiveProgVariableSnapshot *owned=malloc(count*sizeof(*owned));CHECK(owned);size_t required=0;CHECK(JDSP_LiveprogCopyVariables(a,owned,count,&required)==LIVEPROG_RUNTIME_OK);CHECK(required==count);
 LiveProgVariableSnapshot *untouched=malloc(count*sizeof(*untouched));CHECK(untouched);memset(untouched,0xa5,count*sizeof(*untouched));
 publish(a,"@init\ngain=.5;v0=0;v1=1;v2=2;v3=3;v4=4;v5=5;v6=6;v7=7;v8=8;v9=9;\n@sample\nspl0*=gain;\n");
 CHECK(JDSP_LiveprogCopyVariables(a,untouched,count,&required)==LIVEPROG_RUNTIME_REJECTED);CHECK(required>count);for(size_t i=0;i<count*sizeof(*untouched);i++)CHECK(((unsigned char*)untouched)[i]==0xa5);
 CHECK(JDSP_LiveprogSetParameter(a,"gain",.75,&outcome)==LIVEPROG_RUNTIME_OK);CHECK(outcome==LIVEPROG_PARAMETER_RELOAD_REQUIRED);CHECK(variable(a,"gain")==.5f);
 LiveProgSlotInfo slot;CHECK(JDSP_LiveprogGetSlotInfo(a,&slot)==LIVEPROG_RUNTIME_OK);CHECK(slot.loaded && slot.enabled);
#ifdef JDSP_TEST_HOOKS
 CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);
 size_t untouchedCount=567;CHECK(JDSP_LiveprogCopyVariables(a,untouched,count,&untouchedCount)==LIVEPROG_RUNTIME_BUSY);CHECK(untouchedCount==567);
 outcome=LIVEPROG_PARAMETER_APPLIED;CHECK(JDSP_LiveprogSetParameter(a,"gain",1,&outcome)==LIVEPROG_RUNTIME_BUSY);CHECK(outcome==LIVEPROG_PARAMETER_APPLIED);
 CHECK(JDSP_LiveprogSetFrozen(a,1)==LIVEPROG_RUNTIME_BUSY);CHECK(JDSP_LiveprogSetEnabled(a,0)==LIVEPROG_RUNTIME_BUSY);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);
 audio(a,.5,-1,1);
 /* An exhausted revision must not consume an initial candidate before enable restoration. */
 JDSP_LiveprogAdapter *b=JDSP_LiveprogCreate(48000,128);CHECK(b);CHECK(JDSP_LiveprogSetEnabled(b,1)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogSetRevisionForTests(b,UINT64_MAX-1)==LIVEPROG_RUNTIME_OK);
 LiveProgCandidate *c=NULL;LiveProgDiagnostic d;CHECK(JDSP_LiveprogPrepare(b,source,&c,&d)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogTryPublish(b,&c)==LIVEPROG_RUNTIME_REJECTED);CHECK(c);CHECK(JDSP_LiveprogGetSlotInfo(b,&slot)==LIVEPROG_RUNTIME_OK);CHECK(!slot.loaded);CHECK(JDSP_LiveprogDiscard(b,&c)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogBeginClose(b)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogDestroy(&b)==LIVEPROG_RUNTIME_OK);
#endif
 /* A replacement's enable intent commits only with its candidate. */
 CHECK(JDSP_LiveprogSetEnabled(a,1)==LIVEPROG_RUNTIME_OK);publish(a,source);
 LiveProgCandidate *replacement=NULL;LiveProgDiagnostic replacementDiagnostic;
 CHECK(JDSP_LiveprogPrepare(a,"@sample\nspl0=;\n",&replacement,&replacementDiagnostic)==LIVEPROG_RUNTIME_FAILED);CHECK(!replacement);audio(a,.459375,1,1);
 CHECK(JDSP_LiveprogPrepare(a,source,&replacement,&replacementDiagnostic)==LIVEPROG_RUNTIME_OK);
#ifdef JDSP_TEST_HOOKS
 CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogTryPublishConfigured(a,&replacement,0)==LIVEPROG_RUNTIME_BUSY);CHECK(replacement);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);audio(a,.459375,2,1);
#endif
 CHECK(JDSP_LiveprogTryPublishConfigured(a,&replacement,0)==LIVEPROG_RUNTIME_OK);CHECK(!replacement);audio(a,1,-1,0);
 publish(a,source);audio(a,1,-1,0);
 CHECK(JDSP_LiveprogBeginClose(a)==LIVEPROG_RUNTIME_OK);required=567;CHECK(JDSP_LiveprogCopyVariables(a,untouched,count,&required)==LIVEPROG_RUNTIME_CLOSED);CHECK(required==567);
 CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_OK);CHECK(!a);
 int found=0;for(size_t i=0;i<count;i++)if(strcmp(owned[i].name,"gain")==0){CHECK(owned[i].value==.5f);found=1;}CHECK(found);free(owned);free(untouched);
 puts("Linux adapter controls/owned snapshot behavior passed");return 0;
}
