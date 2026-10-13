#include "LiveprogControl.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#define CHECK(c) do { if(!(c)){fprintf(stderr,"check failed %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);} } while(0)
template<class F> static void until(F f) { QElapsedTimer t;t.start();while(!f()){CHECK(t.elapsed()<5000);QCoreApplication::processEvents();QTest::qWait(1);} }
static void write(const QString &p,const QByteArray &s){QFile f(p);CHECK(f.open(QIODevice::WriteOnly));CHECK(f.write(s)==s.size());}
struct Gate { QSemaphore entered,leave; std::atomic<bool> armed{true};std::atomic<int> count{0}; };
static void barrier(int phase,void *p){auto &g=*static_cast<Gate*>(p);if(phase==2){++g.count;if(g.armed.exchange(false)){g.entered.release();CHECK(g.leave.tryAcquire(1,5000));}}}
static void publicationBarrier(LiveProgRuntimeResult result,void *p){auto &g=*static_cast<Gate*>(p);if(result==LIVEPROG_RUNTIME_BUSY && g.armed.exchange(false)){g.entered.release();CHECK(g.leave.tryAcquire(1,5000));}}
static void audio(JDSP_LiveprogAdapter *a,float gain,bool processed=true){float l[2]={1,77},r[2]={1,88};LiveProgAudioBlock b={l,r,1,2};auto result=JDSP_LiveprogProcess(a,&b);if(result!=(processed?LIVEPROG_BLOCK_PROCESSED:LIVEPROG_BLOCK_BYPASSED))fprintf(stderr,"audio result=%d expected processed=%d gain=%g\n",int(result),int(processed),double(gain));CHECK(result==(processed?LIVEPROG_BLOCK_PROCESSED:LIVEPROG_BLOCK_BYPASSED));CHECK(std::fabs(l[0]-gain)<1e-6);CHECK(l[1]==77 && r[1]==88);}
static void destroy(JDSP_LiveprogAdapter *a){CHECK(JDSP_LiveprogBeginClose(a)==LIVEPROG_RUNTIME_OK);CHECK(JDSP_LiveprogDestroy(&a)==LIVEPROG_RUNTIME_OK);}
// Parameter fallback belongs to its originating published source, never a newer selection.
static void parameterSourceOrdering(const QString &path, bool reentrant) {
 auto *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 {
  LiveprogControl control(a);QList<LiveprogCompletion> done;int parameters=0;quint64 selected=0;
  QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  write(path,"@init\ngain=.5;\n@sample\nspl0*=gain;\n");
  control.requestReload(path,true);until([&]{return done.size()==1;});audio(a,.5);
  const QString replacement=path+".replacement";
  write(replacement,"@init\ngain=.75;\n@sample\nspl0*=gain;\n");
  Gate preparation;JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&preparation);
  QObject::connect(&control,&LiveprogControl::parameterFinished,&control,[&](LiveprogParameterCompletion c){
   CHECK(c.parameterResult==LIVEPROG_PARAMETER_RELOAD_REQUIRED);++parameters;
   if(reentrant){
    selected=control.requestReload(replacement,true);
    CHECK(preparation.entered.tryAcquire(1,5000));
    QTimer::singleShot(0,&control,[&]{preparation.leave.release();});
   }
  });
  CHECK(control.requestParameter("gain",.625));
  if(!reentrant){
   selected=control.requestReload(replacement,true);
   CHECK(preparation.entered.tryAcquire(1,5000));
   until([&]{return parameters==1;});
   preparation.leave.release();
  }
  until([&]{for(const auto &c:done)if(c.requestId==selected)return true;return false;});
  for(const auto &c:done)if(c.requestId==selected)CHECK(c.terminal==LiveprogCompletion::Published);
  QTest::qWait(20);CHECK(parameters==1 && done.size()==2);CHECK(done.back().requestId==selected);audio(a,.75);
  JDSP_LiveprogSetPrepareBarrierForTests(a,nullptr,nullptr);control.shutdown();
 }
 destroy(a);
}
// Completion handlers may delete the sender; shutdown must not resume member access.
static void shutdownListenerDeletion(const QString &path, int kind) {
 auto *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 auto *control=new LiveprogControl(a);int published=0,callbacks=0;QObject observer;
 QObject::connect(control,&LiveprogControl::reloadFinished,&observer,[&](LiveprogCompletion c){if(c.terminal==LiveprogCompletion::Published)++published;});
 write(path,"@init\ngain=.5;\n@sample\nspl0*=gain;\n");control->requestReload(path,true);until([&]{return published==1;});
 CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);
 auto remove=[&]{++callbacks;CHECK(callbacks==1);auto *closing=control;control=nullptr;delete closing;};
 QObject::connect(control,&LiveprogControl::reloadFinished,&observer,[&](LiveprogCompletion){remove();});
 QObject::connect(control,&LiveprogControl::parameterFinished,&observer,[&](LiveprogParameterCompletion){remove();});
 if(kind==0){CHECK(control->requestReload(path,true));CHECK(control->requestReload(path,true));}
 if(kind==1){CHECK(control->requestReload(path,true));CHECK(control->requestParameter("gain",.75));}
 if(kind==2){CHECK(control->requestParameter("gain",.75));CHECK(control->requestParameter("gain",.625));}
 control->shutdown();CHECK(!control && callbacks==1);QTest::qWait(20);CHECK(callbacks==1);
 CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);destroy(a);
}
// A reentrant newer start reaches the worker first; obsolete A cannot displace it.
static void reentrantReloadStarted(const QString &path) {
 auto *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 {
  LiveprogControl control(a);QList<LiveprogCompletion> done;bool submitted=false;quint64 selected=0;
  write(path,"@sample\nspl0*=.5;\n");const QString replacement=path+".start";
  write(replacement,"@sample\nspl0*=.75;\n");
  QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  QObject::connect(&control,&LiveprogControl::reloadStarted,&control,[&](quint64,QString){
   if(!submitted){submitted=true;selected=control.requestReload(replacement,true);}
  });
  CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);
  const auto obsolete=control.requestReload(path,true);CHECK(obsolete && selected>obsolete);
  until([&]{return !done.isEmpty();});
  CHECK(done.size()==1 && done[0].requestId==obsolete && done[0].terminal==LiveprogCompletion::Superseded);
  CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);
  until([&]{return done.size()==2;});CHECK(done[1].requestId==selected && done[1].terminal==LiveprogCompletion::Published);
  QTest::qWait(20);CHECK(done.size()==2);audio(a,.75);control.shutdown();
 }
 destroy(a);
}
static void submissionReentrancy(const QString &path,int mode) {
 auto *a=JDSP_LiveprogCreate(48000,128);CHECK(a);auto *control=new LiveprogControl(a);QObject observer;
 QList<LiveprogCompletion> done;QList<LiveprogSubmission> submissions;int legacyStarts=0;quint64 selected=0;
 write(path,"@sample\r\nspl0*=.5;\r\n");const QString replacement=path+".submitted";write(replacement,"@sample\nspl0*=.75;\n");
 QObject::connect(control,&LiveprogControl::reloadFinished,&observer,[&](LiveprogCompletion c){done.append(c);});
 QObject::connect(control,&LiveprogControl::reloadStarted,&observer,[&](quint64,QString){++legacyStarts;});
 QObject::connect(control,&LiveprogControl::reloadSubmitted,&observer,[&](LiveprogSubmission v){
  submissions.append(v);
  if(submissions.size()!=1)return;
  if(mode==0)selected=control->requestReload(replacement,true);
  if(mode==1)control->shutdown();
  if(mode==2){auto *closing=control;control=nullptr;delete closing;}
 });
 if(mode==0)CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);
 const auto first=control->requestReload(path,true);CHECK(first && submissions[0].requestId==first);
 if(mode==0){
  CHECK(submissions.size()==2 && submissions[1].requestId==selected && selected>first);
  until([&]{return !done.isEmpty();});CHECK(done[0].requestId==first && done[0].terminal==LiveprogCompletion::Superseded);
  CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);until([&]{return done.size()==2;});
  CHECK(done[1].requestId==selected && done[1].terminal==LiveprogCompletion::Published);audio(a,.75);
 }else{
  CHECK(done.size()==1 && done[0].requestId==first && done[0].terminal==LiveprogCompletion::Closed);
  CHECK(legacyStarts==0);QTest::qWait(20);CHECK(done.size()==1);audio(a,1,false);
 }
 delete control;destroy(a);
}
int main(int argc,char **argv){
 QCoreApplication app(argc,argv);if(app.arguments().contains("--intentional-failure"))CHECK(false);
 QTemporaryDir dir;CHECK(dir.isValid());const QString path=dir.filePath("source.eel");
 const QByteArray source="// UTF-8: \xc3\xa9\n@init\r\ngain=.5;\r\n@slider\r\ncoefficient=gain;\r\n@sample\r\nspl0*=coefficient;spl1*=coefficient;\r\n";
 if(app.arguments().contains("--review-start-reentrant")){reentrantReloadStarted(path);return 0;}
 for(int kind=0;kind<3;++kind)if(app.arguments().contains("--review-shutdown-"+QString::number(kind))){shutdownListenerDeletion(path,kind);return 0;}
 if(app.arguments().contains("--review-parameter-pending")){parameterSourceOrdering(path,false);return 0;}
 if(app.arguments().contains("--review-parameter-reentrant")){parameterSourceOrdering(path,true);return 0;}
 write(path,source);
 auto *a=JDSP_LiveprogCreate(48000,128);CHECK(a);
 {
  LiveprogControl control(a);QList<LiveprogSubmission> submitted;QStringList events;QList<LiveprogCompletion> done;QList<LiveprogParameterCompletion> params;std::vector<EelVariable> snapshot;
  QObject::connect(&control,&LiveprogControl::reloadSubmitted,&control,[&](LiveprogSubmission v){submitted.append(v);events.append("submitted");});
  QObject::connect(&control,&LiveprogControl::reloadStarted,&control,[&](quint64,QString){events.append("started");});
  QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);events.append("finished");});
  QObject::connect(&control,&LiveprogControl::parameterFinished,&control,[&](LiveprogParameterCompletion c){params.append(c);});
  QObject::connect(&control,&LiveprogControl::variablesReady,&control,[&](std::vector<EelVariable> v){snapshot=std::move(v);});
  Gate gate;JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&gate);
  QElapsedTimer latency;latency.start();auto first=control.requestReload(path,true);CHECK(first && latency.elapsed()<100);
  CHECK(submitted.size()==1 && submitted[0].requestId==first && submitted[0].path==path);
  CHECK(submitted[0].submittedSource==source && submitted[0].sourceSha256==QCryptographicHash::hash(source,QCryptographicHash::Sha256));
  CHECK(events==QStringList({"submitted","started"}));
  CHECK(gate.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);
  CHECK(QFile::remove(path));gate.leave.release();QTest::qWait(20);CHECK(done.isEmpty());
  CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);until([&]{return done.size()==1;});
  CHECK(done[0].requestId==first && done[0].terminal==LiveprogCompletion::Published);CHECK(done[0].submittedSource==source);
  CHECK(done[0].sourceSha256==QCryptographicHash::hash(source,QCryptographicHash::Sha256));CHECK(events.back()=="finished");CHECK(done[0].path==path);audio(a,.5);
  control.requestVariables();until([&]{return !snapshot.empty();});bool found=false;for(const auto &v:snapshot)if(v.name=="gain"){CHECK(std::get<float>(v.value)==.5f);found=true;}CHECK(found);
  auto parameter=control.requestParameter("gain",.25f);until([&]{return params.size()==1;});CHECK(params[0].requestId==parameter && params[0].parameterResult==LIVEPROG_PARAMETER_APPLIED);audio(a,.25);
  parameter=control.requestParameter("unknown",.25f);until([&]{return params.size()==2;});CHECK(params[1].runtimeResult==LIVEPROG_RUNTIME_REJECTED);CHECK(done.size()==1);audio(a,.25);
  // Every invalid byte sequence is a terminal owned failure; previous audio remains active.
  const QList<QByteArray> invalid={QByteArray("@sample\nspl0=1;\0x",18),QByteArray("\xc0\xaf"),QByteArray("\xed\xa0\x80"),QByteArray("\xe2\x82")};
  for(const auto &bytes:invalid){write(path,bytes);auto id=control.requestReload(path,false);int count=done.size();until([&]{return done.size()==count+1;});CHECK(done.back().requestId==id && done.back().terminal==LiveprogCompletion::Failed);CHECK(done.back().submittedSource==bytes);CHECK(done.back().diagnostic.sourceLine==0);audio(a,.25);}
  // A/B supersession while A is in the complete native preparation call.
  write(path,source);gate.armed=true;auto obsolete=control.requestReload(path,false);CHECK(gate.entered.tryAcquire(1,5000));
  const QByteArray replacement="@init\ngain=.75;\n@sample\nspl0*=gain;\n";write(path,replacement);latency.restart();auto latest=control.requestReload(path,true);CHECK(latency.elapsed()<100);CHECK(QFile::remove(path));int count=done.size();gate.leave.release();
  until([&]{return done.size()==count+2;});CHECK(done[count].requestId==obsolete && done[count].terminal==LiveprogCompletion::Superseded);CHECK(done[count+1].requestId==latest && done[count+1].terminal==LiveprogCompletion::Published);CHECK(done.back().submittedSource==replacement);audio(a,.75);
  // RELOAD_REQUIRED captures the persisted source again, rather than claiming an applied control.
  write(path,"@init\ngain=.625;\n@sample\nspl0*=gain;\n");parameter=control.requestParameter("gain",.625f);count=done.size();until([&]{return params.size()==3 && done.size()==count+1;});CHECK(params.back().parameterResult==LIVEPROG_PARAMETER_RELOAD_REQUIRED);CHECK(done.back().terminal==LiveprogCompletion::Published);audio(a,.625);
  // Prepared candidates remain pending under a held lease; newer requests cancel them exactly once.
  write(path,source);gate.armed=true;auto pending=control.requestReload(path,true);CHECK(gate.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);gate.leave.release();QTest::qWait(20);
  write(path,replacement);auto newer=control.requestReload(path,false);count=done.size();until([&]{return done.size()>count;});CHECK(done.back().requestId==pending && done.back().terminal==LiveprogCompletion::Superseded);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);until([&]{return done.size()==count+2;});CHECK(done.back().requestId==newer && done.back().terminal==LiveprogCompletion::Published);audio(a,1,false);
  // shutdown during prepare joins off the callback and delivers exactly one Closed completion.
  write(path,source);gate.armed=true;auto closing=control.requestReload(path,true);CHECK(gate.entered.tryAcquire(1,5000));count=done.size();std::thread release([&]{gate.leave.release();});control.shutdown();release.join();
  CHECK(done.size()==count+1 && done.back().requestId==closing && done.back().terminal==LiveprogCompletion::Closed);QTest::qWait(20);CHECK(done.size()==count+1);control.shutdown();CHECK(control.requestReload(path,true)==0);
  JDSP_LiveprogSetPrepareBarrierForTests(a,nullptr,nullptr);
 }
 destroy(a);
 // Shutdown with a pending timer/held admission leaves no candidate ownership behind.
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);{
  LiveprogControl control(a);QList<LiveprogCompletion> done;QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  Gate g;JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&g);auto id=control.requestReload(path,true);CHECK(g.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);g.leave.release();QTest::qWait(20);CHECK(done.isEmpty());control.shutdown();CHECK(done.size()==1 && done[0].requestId==id && done[0].terminal==LiveprogCompletion::Closed);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);JDSP_LiveprogSetPrepareBarrierForTests(a,nullptr,nullptr);
 }destroy(a);
 // Format invalidation after preparation must reprepare the owned bytes, even after deletion.
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);{
  LiveprogControl control(a);QList<LiveprogCompletion> done;QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  const QByteArray rateSource="@init\ngain=.5;\n@slider\ncoefficient=gain*srate/48000;\n@sample\nspl0*=coefficient;\n";write(path,rateSource);
  Gate preparation,publication;JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&preparation);JDSP_LiveprogSetPublishBarrierForTests(a,publicationBarrier,&publication);
  auto id=control.requestReload(path,true);CHECK(preparation.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);preparation.leave.release();CHECK(publication.entered.tryAcquire(1,5000));
  CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);LiveProgRuntimeFormat format={44100,128,2};CHECK(JDSP_LiveprogConfigure(a,&format,0)==LIVEPROG_RUNTIME_OK);CHECK(QFile::remove(path));publication.leave.release();
  until([&]{return done.size()==1;});CHECK(done[0].requestId==id && done[0].terminal==LiveprogCompletion::Published);CHECK(done[0].submittedSource==rateSource);CHECK(preparation.count==2);audio(a,.459375);
  JDSP_LiveprogSetPrepareBarrierForTests(a,nullptr,nullptr);JDSP_LiveprogSetPublishBarrierForTests(a,nullptr,nullptr);control.shutdown();
 }destroy(a);
 // Accepted parameter changes invalidate a pending candidate, which resets defaults on replacement.
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);{
  LiveprogControl control(a);QList<LiveprogCompletion> done;QList<LiveprogParameterCompletion> parameters;int snapshots=0;
  QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){done.append(c);});
  QObject::connect(&control,&LiveprogControl::parameterFinished,&control,[&](LiveprogParameterCompletion c){parameters.append(c);});
  QObject::connect(&control,&LiveprogControl::variablesReady,&control,[&](std::vector<EelVariable>){++snapshots;});
  write(path,source);control.requestReload(path,true);until([&]{return done.size()==1;});audio(a,.5);
  Gate g;JDSP_LiveprogSetPrepareBarrierForTests(a,barrier,&g);auto id=control.requestReload(path,true);CHECK(g.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);g.leave.release();QTest::qWait(20);CHECK(done.size()==1);
  control.requestParameter("gain",.25);CHECK(QFile::remove(path));CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);until([&]{return parameters.size()==1 && done.size()==2;});CHECK(parameters[0].parameterResult==LIVEPROG_PARAMETER_APPLIED);CHECK(done[1].requestId==id && done[1].terminal==LiveprogCompletion::Published);CHECK(g.count==2);audio(a,.5);
  // A later accepted enable command must remain the intent of the pending replacement.
  write(path,source);g.armed=true;id=control.requestReload(path,true);CHECK(g.entered.tryAcquire(1,5000));CHECK(JDSP_LiveprogAcquireForTests(a)==LIVEPROG_RUNTIME_OK);g.leave.release();QTest::qWait(20);control.requestEnabled(false);CHECK(JDSP_LiveprogReleaseForTests(a)==LIVEPROG_RUNTIME_OK);until([&]{return done.size()==3;});CHECK(done.back().requestId==id);audio(a,1,false);CHECK(!control.active());
  control.requestFrozen(true);control.requestEnabled(true);control.requestVariables();until([&]{return snapshots==1;});audio(a,1,false);CHECK(control.active());
  write(path,source);control.requestReload(path,true);until([&]{return done.size()==4;});audio(a,1,false);
  control.requestFrozen(false);control.requestVariables();until([&]{return snapshots==2;});audio(a,.5);
  JDSP_LiveprogSetPrepareBarrierForTests(a,nullptr,nullptr);control.shutdown();
 }destroy(a);
 // A start listener can shut down immediately without posting to a destroyed worker.
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);{
  LiveprogControl control(a);int terminals=0;QObject::connect(&control,&LiveprogControl::reloadFinished,&control,[&](LiveprogCompletion c){CHECK(c.terminal==LiveprogCompletion::Closed);++terminals;});
  QObject::connect(&control,&LiveprogControl::reloadStarted,&control,[&](quint64,QString){control.shutdown();});write(path,source);CHECK(control.requestReload(path,true));CHECK(terminals==1);QTest::qWait(20);CHECK(terminals==1);
 }destroy(a);
 // A terminal listener can destroy its host before an automatic persisted reload.
 a=JDSP_LiveprogCreate(48000,128);CHECK(a);{
  auto *control=new LiveprogControl(a);int published=0;QObject::connect(control,&LiveprogControl::reloadFinished,control,[&](LiveprogCompletion c){CHECK(c.terminal==LiveprogCompletion::Published);++published;});
  write(path,"@init\ngain=.5;\n@sample\nspl0*=gain;\n");control->requestReload(path,true);until([&]{return published==1;});
  QObject::connect(control,&LiveprogControl::parameterFinished,control,[&](LiveprogParameterCompletion c){CHECK(c.parameterResult==LIVEPROG_PARAMETER_RELOAD_REQUIRED);delete control;control=nullptr;});
  write(path,"@init\ngain=.75;\n@sample\nspl0*=gain;\n");control->requestParameter("gain",.75);until([&]{return !control;});QTest::qWait(20);audio(a,.5);
 }destroy(a);
 parameterSourceOrdering(path,false);parameterSourceOrdering(path,true);
 for(int kind=0;kind<3;++kind)shutdownListenerDeletion(path,kind);
 reentrantReloadStarted(path);
 for(int mode=0;mode<3;++mode)submissionReentrancy(path,mode);
 puts("Queued Linux control ownership/cancellation behavior passed");return 0;
}
