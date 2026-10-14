#include <QApplication>
#include <QAction>
#include "widgets/consoleoutput.h"
#include <QCryptographicHash>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QTableView>
#include <QMessageBox>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include "IAudioService.h"
#include "config/DspConfig.h"
#include "eeleditor.h"
#include "model/eelhighlighter.h"
#include "widgets/codeeditor.h"
#include "widgets/projectview.h"
#include "widgets/VariableWatchWidget.h"
extern "C" {
#include <jdsp_header.h>
}
#ifdef MAINWINDOW_TEST
#include "MainWindow.h"
#endif
#define CHECK(c) do {if(!(c)){fprintf(stderr,"check failed %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);}} while(0)
template<class F> static void until(F f){QElapsedTimer t;t.start();while(!f()){CHECK(t.elapsed()<5000);QCoreApplication::processEvents();QTest::qWait(1);}}
static void write(const QString &p,const QByteArray &s){QFile f(p);CHECK(f.open(QIODevice::WriteOnly));CHECK(f.write(s)==s.size());}
class EmptyAppManager final : public IAppManager {public:QList<AppNode> activeApps() const override{return {};}};
class TestService final : public IAudioService {
public:
 std::unique_ptr<JamesDSPLib> storage=std::make_unique<JamesDSPLib>();JamesDSPLib &dsp=*storage;std::unique_ptr<DspHost> owned;EmptyAppManager apps;
 TestService(){JamesDSPInit(&dsp,16,48000);owned=std::make_unique<DspHost>(&dsp,[this](DspHost::Message m,std::any v){handleMessage(m,std::move(v));});}
 ~TestService() override{owned.reset();JamesDSPFree(&dsp);}
 void update(DspConfig *config) override{CHECK(owned->update(config));}
 void reloadService() override{}
 IAppManager *appManager() override{return &apps;}
 DspHost *host() override{return owned.get();}
 std::vector<IOutputDevice> sinkDevices() override{return {};}
 std::vector<IOutputDevice> outputDevices() override{return {};}
 DspStatus status() override{return {};}
 void reload(const QString &p,bool enabled=true){DspConfig c(false);c.set(DspConfig::liveprog_file,p);c.set(DspConfig::liveprog_enable,enabled);owned->reloadLiveprog(&c);}
 void audio(float gain){dsp.tmpBuffer[0][0]=1;dsp.tmpBuffer[1][0]=1;LiveProgProcess(&dsp,1);CHECK(std::abs(dsp.tmpBuffer[0][0]-gain)<1e-6);}
};
struct Gate{QSemaphore entered,leave;std::atomic<bool> armed{true};};
static void prepareBarrier(int phase,void *p){auto &g=*static_cast<Gate*>(p);if(phase==2 && g.armed.exchange(false)){g.entered.release();CHECK(g.leave.tryAcquire(1,5000));}}
static void reviewRegressions(const QString &path,const QString &only){
 const QByteArray valid="@init\ngain=.5;\n@sample\nspl0*=gain;spl1*=gain;\n";
 if(only.isEmpty() || only=="console"){
  TestService service;EELEditor editor;write(path,valid);editor.openNewScript(path);editor.attachHost(&service);
  auto *console=editor.findChild<ConsoleOutput*>();auto *hl=editor.findChild<EELHighlighter*>();CHECK(console && hl);
  QSignalSpy results(&service,&IAudioService::eelOwnedCompletion);
  for(const auto &bad:{QByteArray("\xc0\xaf"),QByteArray("@sample\nspl0=1;\0x",18)}){
   write(path,bad);int before=results.count();service.reload(path);until([&]{return results.count()==before+1;});
   auto result=qvariant_cast<LiveprogCompletion>(results.last()[0]);CHECK(result.terminal==LiveprogCompletion::Failed);
   CHECK(console->toPlainText().contains(QString::fromUtf8(result.diagnostic.message)));CHECK(hl->getErrorLine()==-1);
  }
  service.reload(path+".missing");until([&]{return results.count()==3;});
  CHECK(console->toPlainText().contains("Cannot open EEL file"));
  write(path,valid);editor.openNewScript(path);Gate g;JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,prepareBarrier,&g);
  service.reload(path);CHECK(g.entered.tryAcquire(1,5000));editor.findChild<CodeEditor*>()->insertPlainText(" ");
  g.leave.release();until([&]{return results.count()==4;});CHECK(console->toPlainText().contains("initialization took"));CHECK(hl->getErrorLine()==-1);
  JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,nullptr,nullptr);
 }
 if(only.isEmpty() || only=="freeze"){
  TestService first,second;write(path,valid);QSignalSpy a(&first,&IAudioService::eelOwnedCompletion),b(&second,&IAudioService::eelOwnedCompletion);
  first.reload(path);second.reload(path);until([&]{return a.count()==1 && b.count()==1;});
  auto *editor=new EELEditor;editor->attachHost(&first);auto *freeze=editor->findChild<QAction*>("actionFreeze");CHECK(freeze);
  freeze->setChecked(true);QTest::qWait(50);first.audio(1);editor->attachHost(&second);QTest::qWait(50);first.audio(.5);QTest::qWait(50);second.audio(1);CHECK(freeze->isChecked());
  editor->attachHost(&second);QTest::qWait(50);second.audio(1);editor->attachHost(nullptr);QTest::qWait(50);second.audio(.5);CHECK(!freeze->isEnabled());
  editor->attachHost(&first);QTest::qWait(50);first.audio(1);editor->close();QTest::qWait(50);first.audio(.5);CHECK(!freeze->isChecked());
  freeze->setChecked(true);QTest::qWait(50);first.audio(1);delete editor;QTest::qWait(50);first.audio(.5);
 }
 if(only.isEmpty() || only=="watch"){
  TestService first,second;write(path,valid);QSignalSpy a(&first,&IAudioService::eelOwnedCompletion),b(&second,&IAudioService::eelOwnedCompletion);
  first.reload(path);second.reload(path);until([&]{return a.count()==1 && b.count()==1;});
  VariableWatchWidget watch;watch.attachHost(&first);watch.setWatching(true);auto *timer=watch.findChild<QTimer*>();auto *table=watch.findChild<QTableView*>("variableView");CHECK(timer && table);
  until([&]{return table->model()->rowCount()>0;});watch.attachHost(&second);CHECK(timer->isActive());CHECK(table->model()->rowCount()==0);
  until([&]{return table->model()->rowCount()>0;});watch.attachHost(&second);CHECK(timer->isActive());
  watch.attachHost(nullptr);CHECK(!timer->isActive() && table->model()->rowCount()==0);watch.attachHost(&first);CHECK(timer->isActive());
  until([&]{return table->model()->rowCount()>0;});
  // Trigger one timeout deterministically; repeated attachment must not accumulate polls.
  timer->setInterval(100000);QSignalSpy enumerated(&first,&IAudioService::eelVariablesEnumerated);
  CHECK(QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection));until([&]{return enumerated.count()>0;});QTest::qWait(30);CHECK(enumerated.count()==1);
  auto *temporary=new TestService;watch.attachHost(temporary);CHECK(timer->isActive());delete temporary;CHECK(!timer->isActive() && table->model()->rowCount()==0);
  watch.attachHost(&second);CHECK(timer->isActive());
  watch.setWatching(false);watch.attachHost(&second);CHECK(!timer->isActive());
 }
}
int main(int argc,char **argv){
 QApplication app(argc,argv);if(app.arguments().contains("--intentional-failure"))CHECK(false);
 QTemporaryDir dir;CHECK(dir.isValid());
 qputenv("XDG_CONFIG_HOME",dir.filePath("config").toUtf8());qputenv("XDG_CACHE_HOME",dir.filePath("cache").toUtf8());
 JamesDSPGlobalMemoryAllocation();
 const QString regression=app.arguments().value(app.arguments().indexOf("--review-regression")+1);
 reviewRegressions(dir.filePath("review.eel"),app.arguments().contains("--review-regression")?regression:QString());
 if(app.arguments().contains("--review-regression"))return 0;
 const QString path=dir.filePath("source.eel"),other=dir.filePath("other.eel");
 const QByteArray valid="@sample\r\nspl0*=gain;spl1*=gain;\r\n@slider\r\nx=1;\r\n@init\r\ngain=.5;\r\n@block\r\nb=1;\r\n";
 write(path,valid);write(other,"@sample\nspl0=spl0;\n");
 {
  TestService service;EELEditor editor;editor.openNewScript(path);editor.attachHost(&service);
  auto *hl=editor.findChild<EELHighlighter*>();auto *code=editor.findChild<CodeEditor*>();auto *projects=editor.findChild<ProjectView*>();CHECK(hl && code && projects);
  QSignalSpy submits(&service,&IAudioService::eelOwnedSubmission),results(&service,&IAudioService::eelOwnedCompletion);CHECK(submits.isValid() && results.isValid());
  service.reload(path);until([&]{return results.count()==1;});service.audio(.5);CHECK(hl->getErrorLine()==-1);
  const char *sections[]={"init","slider","block","sample"};const int sourceLines[]={6,4,8,2};
  for(int bad=0;bad<4;++bad){
   QByteArray source;for(int part:{3,1,0,2}){source+='@'+QByteArray(sections[part])+"\r\n";source+=part==bad?"gain=;\r\n":"gain=.5;\r\n";}
   write(path,source);editor.openNewScript(path);int count=results.count();service.reload(path);until([&]{return results.count()==count+1;});
   auto completion=qvariant_cast<LiveprogCompletion>(results.last()[0]);auto accepted=qvariant_cast<LiveprogSubmission>(submits.last()[0]);
   CHECK(completion.requestId==accepted.requestId && completion.submittedSource==source && accepted.submittedSource==source);
   CHECK(completion.diagnostic.sourceLine==size_t(sourceLines[bad]));CHECK(hl->getErrorLine()==sourceLines[bad]-1);service.audio(.5);
  }
  // Real delayed compilation cannot mark an edited/undo-restored or switched document.
  for(int scenario=0;scenario<3;++scenario){
   write(path,valid);editor.openNewScript(path);Gate g;JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,prepareBarrier,&g);
   int count=results.count();service.reload(path);CHECK(g.entered.tryAcquire(1,5000));
   if(scenario==0){code->moveCursor(QTextCursor::End);code->insertPlainText(" ");code->undo();}
   if(scenario==1)editor.openNewScript(other);
   if(scenario==2){projects->closeCurrentFile();editor.openNewScript(path);}
   g.leave.release();until([&]{return results.count()==count+1;});CHECK(hl->getErrorLine()==-1);JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,nullptr,nullptr);
  }
  int extraCount=0;
  // Failed atomic save never enters the real service reload path.
  QObject::connect(&editor,&EELEditor::executionRequested,&service,[&](QString file){service.reload(file);});
  int before=submits.count();code->moveCursor(QTextCursor::End);code->insertPlainText(" ");
  QTimer dismiss;dismiss.setInterval(1);QObject::connect(&dismiss,&QTimer::timeout,&dismiss,[&]{
   for(auto *widget:QApplication::topLevelWidgets())if(auto *box=qobject_cast<QMessageBox*>(widget)){if(box->isVisible()){box->accept();dismiss.stop();return;}}
  });
  CodeContainerSetSaveCommitFailureForTests(true);dismiss.start();editor.runCode();CodeContainerSetSaveCommitFailureForTests(false);CHECK(submits.count()==before && code->document()->isModified());
  write(path,valid);editor.openNewScript(path);extraCount=results.count();service.reload(path);until([&]{return results.count()==extraCount+1;});
  for(const auto &bad:{QByteArray("\xc0\xaf"),QByteArray("@sample\nspl0=1;\0x",18)}){write(path,bad);extraCount=results.count();service.reload(path);until([&]{return results.count()==extraCount+1;});CHECK(qvariant_cast<LiveprogCompletion>(results.last()[0]).terminal==LiveprogCompletion::Failed);CHECK(hl->getErrorLine()==-1);service.audio(.5);}
  extraCount=results.count();service.reload(path+".missing");until([&]{return results.count()==extraCount+1;});service.audio(.5);
  // Old-host completion arrives after a new host has supplied a marker.
  {
   write(path,valid);editor.openNewScript(path);Gate g;JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,prepareBarrier,&g);service.reload(path);CHECK(g.entered.tryAcquire(1,5000));
   TestService replacement;editor.attachHost(&replacement);QSignalSpy newer(&replacement,&IAudioService::eelOwnedCompletion);
   write(path,"@sample\nspl0=;\n");editor.openNewScript(path);replacement.reload(path);until([&]{return newer.count()==1;});CHECK(hl->getErrorLine()==1);
   extraCount=results.count();g.leave.release();until([&]{return results.count()==extraCount+1;});CHECK(hl->getErrorLine()==1);JDSP_LiveprogSetPrepareBarrierForTests(service.dsp.liveprogAdapter,nullptr,nullptr);
   editor.attachHost(&service);
  }
  // Attachment is replaced, never accumulated; old completion cannot alter the new host's marker.
  editor.attachHost(&service);editor.attachHost(&service);
  write(path,"@sample\nspl0=;\n");editor.openNewScript(path);int count=results.count();service.reload(path);until([&]{return results.count()==count+1;});CHECK(hl->getErrorLine()==1);
 }
 {
  auto *service=new TestService;EELEditor editor;write(path,valid);editor.openNewScript(path);editor.attachHost(service);
  QSignalSpy results(service,&IAudioService::eelOwnedCompletion);service->reload(path);until([&]{return results.count()==1;});
  service->host()->requestEelVariables();delete service;service=nullptr;QTest::qWait(250);
  // Saving and standalone execution stay usable after the host has gone.
  auto *code=editor.findChild<CodeEditor*>();code->moveCursor(QTextCursor::End);code->insertPlainText(" ");editor.saveProject();CHECK(!code->document()->isModified());
  editor.close();QCoreApplication::processEvents();
 }
 // Variable edits report the actual owned outcome, including zero and rejected stale snapshots.
 {
  TestService service;VariableWatchWidget watch;watch.attachHost(&service);
  auto *table=watch.findChild<QTableView*>("variableView");auto *status=watch.findChild<QLabel*>("label");CHECK(table && status);
  QSignalSpy results(&service,&IAudioService::eelOwnedCompletion),parameters(&service,&IAudioService::eelParameterCompleted);
  write(path,"@init\ngain=.5;\n@slider\ncoefficient=gain;\n@sample\nspl0*=coefficient;spl1*=coefficient;\n");service.reload(path);until([&]{return results.count()==1;});
  service.host()->requestEelVariables();until([&]{return table->model()->rowCount()>0;});
  QModelIndex gain;
  for(int row=0;row<table->model()->rowCount();++row){auto idx=table->model()->index(row,0);if(idx.data().toString()=="gain")gain=idx;}
  CHECK(gain.isValid());
  auto edit=[&](double value){
   QTimer::singleShot(0,&watch,[value]{auto *dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());CHECK(dialog);dialog->setDoubleValue(value);dialog->accept();});
   CHECK(QMetaObject::invokeMethod(&watch,"onVariableClicked",Qt::DirectConnection,Q_ARG(QModelIndex,gain)));
  };
  edit(0);until([&]{return parameters.count()==1;});CHECK(qvariant_cast<LiveprogParameterCompletion>(parameters.last()[0]).value==0);CHECK(status->text().contains("applied",Qt::CaseInsensitive));service.audio(0);
  write(path,"@init\ngain=.5;\n@sample\nspl0*=gain;spl1*=gain;\n");service.reload(path);until([&]{return results.count()==2;});
  edit(.75);until([&]{return parameters.count()==2 && results.count()==3;});CHECK(status->text().contains("reload",Qt::CaseInsensitive));service.audio(.5);QFile saved(path);CHECK(saved.open(QIODevice::ReadOnly));CHECK(saved.readAll()=="@init\ngain=.5;\n@sample\nspl0*=gain;spl1*=gain;\n");
  write(path,"@sample\nspl0*=.25;spl1*=.25;\n");service.reload(path);until([&]{return results.count()==4;});
  edit(.75);until([&]{return parameters.count()==3;});CHECK(status->text().contains("rejected",Qt::CaseInsensitive));service.audio(.25);
  const QString ownStatus=status->text();CHECK(service.host()->manipulateEelVariable("unknown",1));until([&]{return parameters.count()==4;});CHECK(status->text()==ownStatus);
  watch.attachHost(&service);watch.attachHost(&service);
 }
 // The modal variable editor must not send to a vanished or replaced host.
 for(bool replace:{false,true}){
  auto *service=new TestService;TestService replacement;VariableWatchWidget watch;watch.attachHost(service);
  auto *table=watch.findChild<QTableView*>("variableView");CHECK(table);
  write(path,"@init\ngain=.5;\n@slider\ncoefficient=gain;\n@sample\nspl0*=coefficient;\n");
  QSignalSpy results(service,&IAudioService::eelOwnedCompletion),parameters(&replacement,&IAudioService::eelParameterCompleted);
  service->reload(path);until([&]{return results.count()==1;});service->host()->requestEelVariables();until([&]{return table->model()->rowCount()>0;});
  QModelIndex gain;for(int row=0;row<table->model()->rowCount();++row){auto idx=table->model()->index(row,0);if(idx.data().toString()=="gain")gain=idx;}CHECK(gain.isValid());
  QTimer::singleShot(0,&watch,[&]{
   auto *dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());CHECK(dialog);
   if(replace)watch.attachHost(&replacement);else{delete service;service=nullptr;}
   dialog->setDoubleValue(-.25);dialog->accept();
  });
  CHECK(QMetaObject::invokeMethod(&watch,"onVariableClicked",Qt::DirectConnection,Q_ARG(QModelIndex,gain)));QTest::qWait(20);CHECK(parameters.count()==0);delete service;
 }
 // Supported owning-thread listeners can delete editor or service synchronously.
 for(int trigger=0;trigger<2;++trigger){
  auto *service=new TestService;auto *editor=new EELEditor;QObject observer;
  write(path,valid);editor->openNewScript(path);editor->attachHost(service);
  if(trigger==0)QObject::connect(service,&IAudioService::eelOwnedSubmission,&observer,[&](LiveprogSubmission){delete editor;editor=nullptr;});
  else QObject::connect(service,&IAudioService::eelOwnedCompletion,&observer,[&](LiveprogCompletion){delete editor;editor=nullptr;});
  service->reload(path);until([&]{return !editor;});QTest::qWait(20);delete service;
 }
 for(int trigger=0;trigger<2;++trigger){
  auto *service=new TestService;EELEditor editor;QObject observer;
  write(path,valid);editor.openNewScript(path);editor.attachHost(service);
  if(trigger==0)QObject::connect(service,&IAudioService::eelOwnedSubmission,&observer,[&](LiveprogSubmission){auto *closing=service;service=nullptr;delete closing;});
  else QObject::connect(service,&IAudioService::eelOwnedCompletion,&observer,[&](LiveprogCompletion){auto *closing=service;service=nullptr;delete closing;});
  service->reload(path);until([&]{return !service;});QTest::qWait(20);editor.close();
 }
#ifdef MAINWINDOW_TEST
 {
  AppConfig::instance().set(AppConfig::SetupDone,true);
  DspConfig::instance().set(DspConfig::liveprog_enable,false);
  DspConfig::instance().set(DspConfig::liveprog_file,QString());
  auto *service=new TestService;
  QObject::connect(&DspConfig::instance(),&DspConfig::updated,service,&IAudioService::update);
  QObject::connect(&DspConfig::instance(),&DspConfig::updatedExternally,service,&IAudioService::update);
  QSignalSpy startup(service,&IAudioService::eelOwnedCompletion);MainWindow window(service,false);until([&]{return startup.count()>0;});
  auto *editor=window.findChild<EELEditor*>();CHECK(editor);
  auto *code=editor->findChild<CodeEditor*>();CHECK(code);
  QSignalSpy submissions(service,&IAudioService::eelOwnedSubmission),results(service,&IAudioService::eelOwnedCompletion);
  for(bool enabled:{false,true}){
   DspConfig::instance().set(DspConfig::liveprog_enable,enabled);
   DspConfig::instance().configBuffered();DspConfig::instance().commit();until([&]{return results.count()==submissions.count();});
   for(const auto &file:{path,path,other}){
    write(file,valid);editor->openNewScript(file);code->moveCursor(QTextCursor::End);code->insertPlainText(" ");
    const QByteArray savedSource=code->toPlainText().toUtf8();
    int before=submissions.count(),finished=results.count();editor->runCode();until([&]{return results.count()>finished;});QTest::qWait(30);
    CHECK(submissions.count()==before+1);CHECK(DspConfig::instance().get<bool>(DspConfig::liveprog_enable)==enabled);
    auto submission=qvariant_cast<LiveprogSubmission>(submissions.last()[0]);CHECK(submission.path==file && submission.submittedSource==savedSource);
    QFile saved(file);CHECK(saved.open(QIODevice::ReadOnly));CHECK(saved.readAll()==savedSource);
   }
  }
 }
#endif
 QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
 puts("Real service/native editor bridge passed");return 0;
}
