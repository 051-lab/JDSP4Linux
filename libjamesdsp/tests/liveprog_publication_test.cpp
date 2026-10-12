#include "LiveprogControl.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSemaphore>
#include <QTemporaryFile>
#include <QTest>
#include <atomic>
#include <cstdio>
#include <cstdlib>
extern "C" {
#include "jdsp_header.h"
}
#define CHECK(c) do {if(!(c)){fprintf(stderr,"check failed %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);}} while(0)
struct Gate {QSemaphore entered,leave;std::atomic<bool> first{true};};
static void prepared(int phase,void *p){auto &g=*static_cast<Gate*>(p);if(phase==2 && g.first.exchange(false)){g.entered.release();CHECK(g.leave.tryAcquire(1,5000));}}
int main(int argc,char **argv){
 QCoreApplication app(argc,argv);if(app.arguments().contains("--intentional-failure"))CHECK(false);
 JamesDSPGlobalMemoryAllocation();JamesDSPLib d={};JamesDSPInit(&d,64,48000);QTemporaryFile file;CHECK(file.open());QByteArray source="@init\ngain=.5;\n@sample\nspl0*=gain;\n";CHECK(file.write(source)==source.size());CHECK(file.flush());
 {
  LiveprogControl control(d.liveprogAdapter);QList<LiveprogCompletion> done;QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  Gate g;JDSP_LiveprogSetPrepareBarrierForTests(d.liveprogAdapter,prepared,&g);QElapsedTimer latency;latency.start();auto id=control.requestReload(file.fileName(),true);CHECK(id && latency.elapsed()<100);
  CHECK(g.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(d.liveprogAdapter)==LIVEPROG_RUNTIME_OK);g.leave.release();QTest::qWait(20);CHECK(done.empty());CHECK(JDSP_LiveprogReleaseForTests(d.liveprogAdapter)==LIVEPROG_RUNTIME_OK);
  QElapsedTimer wait;wait.start();while(done.empty()){CHECK(wait.elapsed()<5000);QTest::qWait(1);}CHECK(done.size()==1 && done[0].requestId==id && done[0].terminal==LiveprogCompletion::Published);CHECK(done[0].submittedSource==source);
  d.tmpBuffer[0][0]=1;d.tmpBuffer[1][0]=1;LiveProgProcess(&d,1);CHECK(d.tmpBuffer[0][0]==.5f);
  JDSP_LiveprogSetPrepareBarrierForTests(d.liveprogAdapter,nullptr,nullptr);control.shutdown();
 }
 LiveProgDestructor(&d);CHECK(LiveProgSetVariable(&d,"gain",1)==0);LiveProgConstructor(&d);CHECK(d.liveprogAdapter);JamesDSPFree(&d);JamesDSPGlobalMemoryDeallocation();puts("Prompt request/delayed shared publication passed");return 0;
}
