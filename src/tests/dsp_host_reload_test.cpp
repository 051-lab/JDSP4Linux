#include <cstdio>
#include <cstdlib>
#define CHECK(c) do {if(!(c)){fprintf(stderr,"check failed %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);}} while(0)

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QThread>
#include <QSemaphore>
#include <atomic>
#include <thread>

#include "audio/base/DspHost.h"
#include "config/DspConfig.h"

#include <cmath>

extern "C" {
#include <jdsp_header.h>
void JamesDSPProcess(JamesDSPLib*, size_t);
}

template<class F> static void until(F f){QElapsedTimer t;t.start();while(!f()){CHECK(t.elapsed()<5000);QCoreApplication::processEvents();QThread::msleep(1);}}

static void writeScript(const QString &path, const QByteArray &source)
{
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(source) == source.size());
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    if(application.arguments().contains("--intentional-failure"))CHECK(false);
    QTemporaryDir temporary;
    CHECK(temporary.isValid());
    const QString validPath = temporary.path() + "/valid.eel";
    writeScript(validPath, "@init\ngain = 2;\n@sample\nspl0 *= gain; spl1 *= gain;\n");
    const QString recoveredPath = temporary.path() + "/recovered.eel";
    writeScript(recoveredPath, "@init\ngain = 3;\n@sample\nspl0 *= gain; spl1 *= gain;\n");
    const QString invalidPath = temporary.path() + "/invalid.eel";
    writeScript(invalidPath, "@init\ngain = 99;\n@sample\nspl0 = ;\n");
    const QString crlfPath = temporary.path() + "/crlf.eel";
    writeScript(crlfPath, "@sample\r\nspl0 *= gain; spl1 *= gain;\r\n@init\r\ngain = 2;\r\n");

    JamesDSPGlobalMemoryAllocation();
    JamesDSPLib dsp = {};
    JamesDSPInit(&dsp, 16, 48000.0f);
    {
        QList<QList<QString>> compilerResults;
        QList<LiveprogSubmission> submitted;QList<LiveprogCompletion> owned;QList<LiveprogParameterCompletion> parameters;std::vector<EelVariable> variables;QString output;int snapshots=0;
        DspHost host(&dsp, [&](DspHost::Message message, std::any value) {
            if (message == DspHost::EelCompilerResult)
                compilerResults.append(std::any_cast<QList<QString>>(value));
            if(message==DspHost::EelOwnedSubmission)submitted.append(std::any_cast<LiveprogSubmission>(value));
            if(message==DspHost::EelOwnedCompletion)owned.append(std::any_cast<LiveprogCompletion>(value));
            if(message==DspHost::EelParameterCompletion)parameters.append(std::any_cast<LiveprogParameterCompletion>(value));
            if(message==DspHost::EelVariablesReady){variables=std::any_cast<std::vector<EelVariable>>(value);++snapshots;}
            if(message==DspHost::EelWriteOutputBuffer)output+=std::any_cast<QString>(value);
        });

        DspConfig config(false);

        config.set(DspConfig::tone_filtertype, 0);
        config.set(DspConfig::tone_interpolation, 0);
        config.set(DspConfig::tone_eq, QStringLiteral("1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;0;0;0;0;0;0;0;0;0;0;0;0;0;0;0"));
        CHECK(host.update(&config));
        config.set(DspConfig::tone_eq, QStringLiteral("1;2;3"));
        CHECK(host.update(&config));
        config.set(DspConfig::tone_eq, QStringLiteral("1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;0;0;0;0;0;0;0;0;0;0;0;0;0;0;nan"));
        CHECK(host.update(&config));
        for (size_t i = 0; i < 16; ++i)
        {
            dsp.tmpBuffer[0][i] = 0.25f;
            dsp.tmpBuffer[1][i] = -0.25f;
        }
        JamesDSPProcess(&dsp, 16);
        for (size_t i = 0; i < 16; ++i)
            CHECK(std::isfinite(dsp.tmpBuffer[0][i]) && std::isfinite(dsp.tmpBuffer[1][i]));

        config.set(DspConfig::compander_response,
                   QStringLiteral("95;200;400;800;1600;3400;7500;0;0;0;0;0;0;0"));
        CHECK(host.update(&config));
        config.set(DspConfig::compander_response,
                   QStringLiteral("95;200;400"));
        CHECK(host.update(&config));
        config.set(DspConfig::compander_response,
                   QStringLiteral("95;200;400;800;1600;3400;7500;0;0;0;0;0;0;nan"));
        CHECK(host.update(&config));
        for (size_t i = 0; i < 16; ++i)
        {
            dsp.tmpBuffer[0][i] = 0.125f;
            dsp.tmpBuffer[1][i] = -0.125f;
        }
        JamesDSPProcess(&dsp, 16);
        for (size_t i = 0; i < 16; ++i)
            CHECK(std::isfinite(dsp.tmpBuffer[0][i]) && std::isfinite(dsp.tmpBuffer[1][i]));

        auto reload=[&](const QString &path,bool enabled=true){
            int count=owned.size(),accepted=submitted.size();
            config.set(DspConfig::liveprog_file,path);config.set(DspConfig::liveprog_enable,enabled);
            host.reloadLiveprog(&config);
            CHECK(submitted.size()==accepted+1 && submitted.back().path==path);
            CHECK(submitted.back().sourceSha256==QCryptographicHash::hash(submitted.back().submittedSource,QCryptographicHash::Sha256));
            until([&]{return owned.size()==count+1;});
            CHECK(owned.back().requestId==submitted.back().requestId);
            CHECK(owned.back().submittedSource==submitted.back().submittedSource && owned.back().sourceSha256==submitted.back().sourceSha256);
            return owned.back();
        };
        auto audio=[&](float gain){dsp.tmpBuffer[0][0]=1;dsp.tmpBuffer[1][0]=1;LiveProgProcess(&dsp,1);CHECK(std::fabs(dsp.tmpBuffer[0][0]-gain)<1e-6);};
        auto result=reload(temporary.filePath("missing-initial.eel"));CHECK(result.terminal==LiveprogCompletion::Failed);CHECK(!host.liveprogActive());audio(1);
        result=reload(validPath);CHECK(result.terminal==LiveprogCompletion::Published);CHECK(host.liveprogActive());audio(2);
        const auto validId=result.requestId;
        result=reload(crlfPath);CHECK(result.requestId>validId && result.terminal==LiveprogCompletion::Published);CHECK(result.submittedSource.contains("\r\n"));audio(2);
        for(const QString &path:{temporary.filePath("missing.eel"),invalidPath,temporary.path()}){result=reload(path,false);CHECK(result.terminal==LiveprogCompletion::Failed);CHECK(result.diagnostic.message[0]);CHECK(host.liveprogActive());audio(2);}
        writeScript(invalidPath,QByteArray("@sample\nspl0=1;\0x",18));result=reload(invalidPath,false);CHECK(result.terminal==LiveprogCompletion::Failed && result.diagnostic.sourceLine==0);audio(2);
        // Reordered CRLF compilation failures keep owned section/source locations.
        const QString sections[]={"init","slider","block","sample"};
        const LiveProgSection kinds[]={LIVEPROG_SECTION_INIT,LIVEPROG_SECTION_SLIDER,LIVEPROG_SECTION_BLOCK,LIVEPROG_SECTION_SAMPLE};
        for(int bad=0;bad<4;++bad){QByteArray bytes;for(int section:{3,1,0,2}){bytes+='@'+sections[section].toUtf8()+"\r\n";bytes+=section==bad?"gain=;\r\n":"gain=2;\r\n";}writeScript(invalidPath,bytes);result=reload(invalidPath);CHECK(result.terminal==LiveprogCompletion::Failed);CHECK(result.diagnostic.kind==LIVEPROG_DIAGNOSTIC_COMPILE && result.diagnostic.section==kinds[bad]);CHECK(result.diagnostic.sectionLine==1);const size_t lines[]={6,4,8,2};CHECK(result.diagnostic.sourceLine==lines[bad]);audio(2);}
        const QByteArray controls="@sample\r\nspl0*=coefficient;\r\n@block\r\nblocks+=1;\r\n@init\r\ngain=.5;blocks=0;\r\n@slider\r\ncoefficient=gain;\r\n";
        writeScript(recoveredPath,controls);result=reload(recoveredPath);CHECK(result.terminal==LiveprogCompletion::Published);CHECK(result.sourceSha256==QCryptographicHash::hash(controls,QCryptographicHash::Sha256));audio(.5);
        CHECK(host.manipulateEelVariable("gain",.25));until([&]{return parameters.size()==1;});CHECK(parameters.back().parameterResult==LIVEPROG_PARAMETER_APPLIED);audio(.25);
        CHECK(host.manipulateEelVariable("unknown",.25));until([&]{return parameters.size()==2;});CHECK(parameters.back().runtimeResult==LIVEPROG_RUNTIME_REJECTED);audio(.25);
        host.requestEelVariables();until([&]{return snapshots==1;});CHECK(host.enumEelVariables().size()==variables.size());bool found=false;for(const auto &v:variables)if(v.name=="gain"){CHECK(std::get<float>(v.value)==.25f);found=true;}CHECK(found);
        host.freezeLiveprogExecution(true);host.requestEelVariables();until([&]{return snapshots==2;});CHECK(host.liveprogActive());audio(1);
        reload(recoveredPath);audio(1);host.freezeLiveprogExecution(false);host.requestEelVariables();until([&]{return snapshots==3;});audio(.5);
        writeScript(recoveredPath,"@init\ngain=.625;\n@sample\nspl0*=gain;\n");reload(recoveredPath);audio(.625);
        writeScript(recoveredPath,"@init\ngain=.75;\n@sample\nspl0*=gain;\n");int before=owned.size();CHECK(host.manipulateEelVariable("gain",.75));until([&]{return parameters.size()==3 && owned.size()==before+1;});CHECK(parameters.back().parameterResult==LIVEPROG_PARAMETER_RELOAD_REQUIRED);CHECK(owned.back().terminal==LiveprogCompletion::Published);audio(.75);
        writeScript(recoveredPath,"@init\nprintf(\"host-init\");\n@sample\nspl0*=.5;\n");reload(recoveredPath);CHECK(output.contains("host-init"));audio(.5);
        result=reload(validPath,false);CHECK(result.terminal==LiveprogCompletion::Published);CHECK(!host.liveprogActive());audio(1);
    }
    // Destruction must drain audio already inside the host listener before
    // releasing the std::function capture that the callback is still using.
    {
        QSemaphore entered,leave;
        std::atomic<bool> destroyed{false};int published=0;
        auto *host=new DspHost(&dsp,[&,marker=std::string(64,'x')](DspHost::Message message,std::any value){
            if(message==DspHost::EelOwnedCompletion && std::any_cast<LiveprogCompletion>(value).terminal==LiveprogCompletion::Published)++published;
            if(message==DspHost::EelWriteOutputBuffer){entered.release();CHECK(leave.tryAcquire(1,5000));CHECK(marker[0]=='x');}
        });
        writeScript(recoveredPath,"@sample\nprintf(\"host-audio\");spl0*=.5;\n");DspConfig config(false);config.set(DspConfig::liveprog_file,recoveredPath);config.set(DspConfig::liveprog_enable,true);host->reloadLiveprog(&config);until([&]{return published==1;});
        std::thread audio([&]{dsp.tmpBuffer[0][0]=1;dsp.tmpBuffer[1][0]=1;LiveProgProcess(&dsp,1);});CHECK(entered.tryAcquire(1,5000));
        std::thread release([&]{QElapsedTimer t;t.start();while(!__atomic_load_n(&dsp.processingPaused,__ATOMIC_SEQ_CST) && !destroyed.load()){CHECK(t.elapsed()<5000);std::this_thread::yield();}CHECK(!destroyed.load() && __atomic_load_n(&dsp.processingPaused,__ATOMIC_SEQ_CST));leave.release();});
        delete host;destroyed=true;release.join();audio.join();
    }
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    JamesDSPFree(&dsp);
    JamesDSPGlobalMemoryDeallocation();
    puts("Owned asynchronous Linux host integration passed");
    return 0;
}
