#include <glib.h>
#ifdef USE_PULSEAUDIO
#include "audio/pulseaudio/PulsePipelineManager.h"
#include "audio/pulseaudio/PulseAudioService.h"
#include <thread>
#include <chrono>
#else
#include "audio/pipewire/PipewireAudioService.h"
#endif
#include <QApplication>
#include <QFile>
#include <QDir>
#include <QJsonObject>
#include <QJsonDocument>
#include <QSocketNotifier>
#include <QTimer>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <unistd.h>
#include "config/AppConfig.h"
#include "config/DspConfig.h"
#include "audio/base/DspHost.h"
#define CHECK(c) do {if(!(c)){fprintf(stderr,"CHECK failed %s:%d: %s\n",__FILE__,__LINE__,#c);return 1;}} while(0)
static void event(QJsonObject value){auto json=QJsonDocument(value).toJson(QJsonDocument::Compact);printf("JDSP_EVENT %s\n",json.constData());fflush(stdout);}
int main(int argc,char **argv){
 QApplication app(argc,argv);
 QCoreApplication::setApplicationName("jamesdsp");
 g_set_prgname("jamesdsp");
 g_set_application_name("jamesdsp");
 QDir().mkpath(qEnvironmentVariable("XDG_CONFIG_HOME")+"/jamesdsp");
 if(app.arguments().contains("--intentional-failure"))CHECK(false);
 const bool startupClose=app.arguments().contains("--startup-close");
 CHECK(app.arguments().size()==(startupClose?4:3));
 const QString valid=app.arguments()[1],invalid=app.arguments()[2];
 CHECK(QFile::exists(valid) && QFile::exists(invalid));
 CHECK(qEnvironmentVariable("JDSP_VALIDATION_PRIVATE")=="1");
 CHECK(!qEnvironmentVariable("XDG_RUNTIME_DIR").isEmpty() && qEnvironmentVariable("PULSE_SINK")=="jdsp_validation_output");
 AppConfig::instance().set(AppConfig::AudioOutputUseDefault,false);
 AppConfig::instance().set(AppConfig::AudioOutputDevice,QString("jdsp_validation_output"));
 AppConfig::instance().set(AppConfig::AudioAppBlocklist,QStringList());
 AppConfig::instance().set(AppConfig::AudioAppBlocklistInvert,false);
 auto createService=[]() -> std::unique_ptr<IAudioService> {
#ifdef USE_PULSEAUDIO
  return std::make_unique<PulseAudioService>();
#else
  return std::make_unique<PipewireAudioService>();
#endif
 };
 if(startupClose){
  auto earlyService=createService();
#ifdef USE_PULSEAUDIO
  // Reproduce a stop requested while the worker is still doing startup work.
  auto manager=std::make_shared<PulsePipelineManager>();
  manager->link();
  std::thread worker([manager]{std::this_thread::sleep_for(std::chrono::milliseconds(100));manager->runLoop();});
  manager->terminateLoop();worker.join();manager.reset();
#endif
  earlyService.reset();
  event({{"event","startup_closed"}});
  QTimer::singleShot(1000,&app,&QCoreApplication::quit);
  return app.exec();
 }
 auto service=createService();
 CHECK(service->host());
 DspConfig config(false);config.loadDefault();config.set(DspConfig::master_enable,true);config.set(DspConfig::master_postgain,0);
 for(const auto key:{DspConfig::bass_enable,DspConfig::compander_enable,DspConfig::convolver_enable,DspConfig::crossfeed_enable,DspConfig::ddc_enable,DspConfig::graphiceq_enable,DspConfig::reverb_enable,DspConfig::stereowide_enable,DspConfig::tone_enable,DspConfig::tube_enable})config.set(key,false);
 QString pending;
 auto connectService=[&]{
 QObject::connect(service.get(),&IAudioService::eelOwnedCompletion,&app,[&](LiveprogCompletion result){
  event({{"event","completion"},{"command",pending},{"request_id",double(result.requestId)},{"terminal",int(result.terminal)},{"runtime_result",int(result.runtimeResult)},{"message",QString::fromUtf8(result.diagnostic.message)}});
 });
 };
 connectService();
 QByteArray buffered;
 QSocketNotifier input(STDIN_FILENO,QSocketNotifier::Read);
 QObject::connect(&input,&QSocketNotifier::activated,&app,[&]{
  char bytes[4096];auto count=::read(STDIN_FILENO,bytes,sizeof(bytes));
  if(count<=0){app.exit(2);return;}
  buffered.append(bytes,count);
  while(buffered.contains('\n')){
   auto end=buffered.indexOf('\n');QString command=QString::fromUtf8(buffered.left(end));buffered.remove(0,end+1);
   if(command=="status"){
    const auto status=service->status();
    event({{"event","status"},{"command",command},{"rate",QString::fromStdString(status.SamplingRate)}});continue;
   }
   if(command=="restart"){
    input.setEnabled(false);service.reset();
    QTimer::singleShot(1000,&app,[&]{
     service=createService();connectService();pending="restart";
     config.set(DspConfig::master_enable,true);config.set(DspConfig::liveprog_file,valid);config.set(DspConfig::liveprog_enable,true);
     service->update(&config);input.setEnabled(true);event({{"event","configured"},{"command","restart"}});
    });return;
   }
   if(command=="quit"){input.setEnabled(false);service.reset();event({{"event","closed"}});QTimer::singleShot(1000,&app,&QCoreApplication::quit);return;}
   if(command=="freeze" || command=="unfreeze"){
    service->host()->freezeLiveprogExecution(command=="freeze");event({{"event","control"},{"command",command}});continue;
   }
   if(command!="gain" && command!="bypass" && command!="invalid" && command!="transport"){event({{"event","error"},{"command",command}});app.exit(3);return;}
   pending=command;
   config.set(DspConfig::liveprog_file,command=="invalid"?invalid:valid);
   config.set(DspConfig::master_enable,command!="transport");
   config.set(DspConfig::liveprog_enable,command!="bypass" && command!="transport");service->update(&config);
   event({{"event","configured"},{"command",command}});
  }
 });
 event({{"event","ready"}});
 QTimer::singleShot(120000,&app,[&]{event({{"event","timeout"}});app.exit(4);});
 int result=app.exec();service.reset();return result;
}
