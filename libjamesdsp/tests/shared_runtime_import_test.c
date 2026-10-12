/* Real Linux archive integration; checks remain active under NDEBUG. */
#include "Effects/liveprogRuntime.h"
#include "EELStdOutExtension.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"check failed: %s:%d: %s\n",__FILE__,__LINE__,#c); exit(1); } } while (0)
static char captured[128];
static void capture(const char *text,void *opaque) {
    CHECK(opaque==captured);
    CHECK(strlen(captured)+strlen(text)<sizeof(captured));
    strcat(captured,text);
}
static float variable(LiveProgRuntime *r,const char *name) {
    size_t count=0,needed=0;
    CHECK(LiveProgRuntimeCopyVariables(r,0,NULL,0,&count)==LIVEPROG_RUNTIME_OK);
    LiveProgVariableSnapshot *entries=calloc(count,sizeof(*entries));CHECK(entries);
    CHECK(LiveProgRuntimeCopyVariables(r,0,entries,count,&needed)==LIVEPROG_RUNTIME_OK);
    CHECK(needed==count);float value=0;int found=0;
    for(size_t i=0;i<count;i++) if(strcmp(entries[i].name,name)==0) {value=entries[i].value;found=1;}
    free(entries);CHECK(found);return value;
}
static void process(LiveProgRuntime *r,LiveProgProcessingLease *lease,size_t frames,float gain) {
    float left[128],right[128];
    for(size_t i=0;i<128;i++){left[i]=1;right[i]=-1;}
    CHECK(LiveProgRuntimeTryAcquire(r,lease)==LIVEPROG_RUNTIME_OK);
    size_t required=999;
    CHECK(LiveProgRuntimeCopyVariables(r,0,NULL,0,&required)==LIVEPROG_RUNTIME_BUSY);
    CHECK(required==999);
    CHECK(LiveProgRuntimeSetEnabled(r,0,1)==LIVEPROG_RUNTIME_BUSY);
    LiveProgAudioBlock block={left,right,frames,128};unsigned int mask=99;
    CHECK(LiveProgProcessingLeaseProcessBlock(lease,&block,&mask)==LIVEPROG_BLOCK_PROCESSED);
    CHECK(mask==1);
    CHECK(LiveProgProcessingLeaseRelease(lease)==LIVEPROG_RUNTIME_OK);
    for(size_t i=0;i<frames;i++){CHECK(fabsf(left[i]-gain)<1e-6f);CHECK(fabsf(right[i]+gain)<1e-6f);}
    for(size_t i=frames;i<128;i++){CHECK(left[i]==1);CHECK(right[i]==-1);}
}
int main(int argc,char **argv) {
    if(argc==2 && strcmp(argv[1],"--intentional-failure")==0)CHECK(0);
    const LiveProgRuntimeFormat initial={48000,77,2};
    LiveProgRuntime *r=LiveProgRuntimeCreate(1,&initial);CHECK(r);
    LiveProgProcessingLease *lease=LiveProgProcessingLeaseCreate();CHECK(lease);
    LiveProgCandidate *candidate=NULL;LiveProgDiagnostic diagnostic;
    setStdOutHandler(capture,captured);
    const char *source="@init\nblocks=0;samples=0;history=0;gain=.5;printf(\"shared-runtime-ok\\n\");\n"
        "@slider\ncoefficient=gain*srate/48000;\n@block\nblocks+=1;\n"
        "@sample\nsamples+=1;history+=1;spl0*=coefficient;spl1*=coefficient;\n";
    CHECK(LiveProgRuntimePrepareWithDiagnostic(r,0,source,&candidate,&diagnostic)==LIVEPROG_RUNTIME_OK);
    CHECK(strcmp(captured,"shared-runtime-ok\n")==0);setStdOutHandler(NULL,NULL);
    CHECK(LiveProgRuntimePublish(r,&candidate)==LIVEPROG_RUNTIME_OK);CHECK(!candidate);
    CHECK(LiveProgRuntimeSetEnabled(r,0,1)==LIVEPROG_RUNTIME_OK);
    const size_t frames[]={1,2,7,32,77};
    for(size_t i=0;i<5;i++)process(r,lease,frames[i],.5f);
    CHECK(variable(r,"blocks")==5);CHECK(variable(r,"samples")==119);CHECK(variable(r,"history")==119);
    LiveProgParameterResult outcome;
    CHECK(LiveProgRuntimeSetParameter(r,0,"gain",.25f,&outcome)==LIVEPROG_RUNTIME_OK);CHECK(outcome==LIVEPROG_PARAMETER_APPLIED);
    CHECK(variable(r,"history")==119);
    CHECK(LiveProgRuntimeSetParameter(r,0,"gain",NAN,&outcome)==LIVEPROG_RUNTIME_REJECTED);CHECK(outcome==LIVEPROG_PARAMETER_REJECTED);
    CHECK(LiveProgRuntimeSetParameter(r,0,"does_not_exist",1,&outcome)==LIVEPROG_RUNTIME_REJECTED);CHECK(outcome==LIVEPROG_PARAMETER_REJECTED);
    LiveProgRuntimeFormat changed={48000,128,2};
    CHECK(LiveProgRuntimeConfigure(r,&changed,0)==LIVEPROG_RUNTIME_OK);CHECK(variable(r,"history")==119);
    changed.effectiveRate=44100;
    CHECK(LiveProgRuntimeConfigure(r,&changed,0)==LIVEPROG_RUNTIME_OK);
    CHECK(variable(r,"history")==0);CHECK(variable(r,"gain")==.25f);CHECK(variable(r,"srate")==44100);
    process(r,lease,7,.2296875f);
    const char *invalid="@init\nx=0;\n@block\nb=0;\n@block\nb=1;\n@sample\nspl0=spl0;\n";
    CHECK(LiveProgRuntimePrepareWithDiagnostic(r,0,invalid,&candidate,&diagnostic)==LIVEPROG_RUNTIME_FAILED);CHECK(!candidate);
    CHECK(diagnostic.kind==LIVEPROG_DIAGNOSTIC_DUPLICATE_SECTION);CHECK(diagnostic.section==LIVEPROG_SECTION_BLOCK);CHECK(diagnostic.sourceLine==5);
    process(r,lease,1,.2296875f);CHECK(variable(r,"history")==8);
    CHECK(LiveProgRuntimePrepareWithDiagnostic(r,0,"@sample\nspl0=1/0;spl1=0/0;\n",&candidate,&diagnostic)==LIVEPROG_RUNTIME_OK);
    CHECK(LiveProgRuntimePublish(r,&candidate)==LIVEPROG_RUNTIME_OK);
    process(r,lease,2,0);
    LiveProgProcessingStats stats;
    CHECK(LiveProgRuntimeGetProcessingStats(r,&stats)==LIVEPROG_RUNTIME_OK);CHECK(stats.nonfiniteSampleCount==4);
    size_t reclaimed=0;CHECK(LiveProgRuntimeReclaim(r,&reclaimed)==LIVEPROG_RUNTIME_OK);CHECK(reclaimed==2);
    CHECK(LiveProgRuntimeBeginClose(r)==LIVEPROG_RUNTIME_OK);
    CHECK(LiveProgRuntimeDestroy(&r)==LIVEPROG_RUNTIME_OK);CHECK(!r);
    CHECK(LiveProgProcessingLeaseDestroy(&lease)==LIVEPROG_RUNTIME_OK);CHECK(!lease);
    puts("shared runtime Linux archive behavior passed");return 0;
}
