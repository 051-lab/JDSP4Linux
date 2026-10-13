#ifndef IAUDIOSERVICE_H
#define IAUDIOSERVICE_H

#include "DspHost.h"
#include "EelVariable.h"
#include "IOutputDevice.h"
#include "DspStatus.h"
#include "EventArgs.h"
#include "IAppManager.h"
#include "data/PresetManager.h"

#include <QObject>
#include <QPointer>
#include <memory>

class DspConfig;

class IAudioService : public QObject
{
    Q_OBJECT
public:
    IAudioService() {
        connect(this, &IAudioService::outputDeviceChanged, &PresetManager::instance(), &PresetManager::onOutputDeviceChanged);
    }

    virtual ~IAudioService() {}

public slots:
    virtual void update(DspConfig* config) = 0;

    virtual void reloadService() = 0;

    virtual IAppManager* appManager() = 0;
    virtual DspHost* host() = 0;

    virtual std::vector<IOutputDevice> sinkDevices() = 0;
    virtual std::vector<IOutputDevice> outputDevices() = 0;
    virtual DspStatus status() = 0;

    void reloadLiveprog();
    void enumerateLiveprogVariables();
    void runBenchmarks();

    void handleMessage(DspHost::Message msg, std::any arg);

signals:
    void eelOwnedSubmission(LiveprogSubmission);
    void eelOwnedCompletion(LiveprogCompletion);
    void eelParameterCompleted(LiveprogParameterCompletion);
    void eelCompilationStarted(const QString& scriptName);
    void eelCompilationFinished(int ret, const QString& retMsg, const QString& msg, const QString& scriptName, float initMs);
    void eelOutputReceived(const QString& output);
    void eelVariablesEnumerated(const std::vector<EelVariable>& vars);
    void convolverInfoChanged(const ConvolverInfoEventArgs& args);
    void logOutputReceived(const QString& output);
    void outputDeviceChanged(const QString& deviceName, const QString& deviceId, const QString& outputRouteName);
    void benchmarkDone();
};

inline void IAudioService::reloadLiveprog()
{
    host()->reloadLiveprog();
}

inline void IAudioService::enumerateLiveprogVariables()
{
    this->host()->requestEelVariables();
}

inline void IAudioService::runBenchmarks()
{
    host()->runBenchmarks();
}

inline void IAudioService::handleMessage(DspHost::Message msg, std::any value)
{
    switch(msg)
    {
    case DspHost::EelOwnedSubmission:
        emit eelOwnedSubmission(std::any_cast<LiveprogSubmission>(value));break;
    case DspHost::EelOwnedCompletion: {
        auto result=std::any_cast<LiveprogCompletion>(value);
        QPointer<IAudioService> guard(this);
        emit eelOwnedCompletion(result);
        if (!guard) break;
        if(result.terminal==LiveprogCompletion::Published || result.terminal==LiveprogCompletion::Failed){
            int ret=result.terminal==LiveprogCompletion::Published ? 1:(result.diagnostic.loadResult<0 ? result.diagnostic.loadResult:-7);
            emit eelCompilationFinished(ret,ret>0 ? QStringLiteral("LiveProg published"):QStringLiteral("LiveProg failed"),QString::fromUtf8(result.diagnostic.message),result.path,float(result.durationMs));
        }
        break;
    }
    case DspHost::EelParameterCompletion:
        emit eelParameterCompleted(std::any_cast<LiveprogParameterCompletion>(value));break;
    case DspHost::EelVariablesReady:
        emit eelVariablesEnumerated(std::any_cast<std::vector<EelVariable>>(value));break;
    case DspHost::EelCompilerResult: {
        auto args = std::any_cast<QList<QString>>(value);
        int ret = args[0].toInt();

        emit eelCompilationFinished(ret, args[4], args[1], args[2], args[3].toFloat());
        break;
    }
    case DspHost::EelCompilerStart:
        emit eelCompilationStarted(std::any_cast<QString>(value));
        break;
    case DspHost::EelWriteOutputBuffer:
        emit eelOutputReceived(std::any_cast<QString>(value));
        break;
    case DspHost::ConvolverInfoChanged:
        emit convolverInfoChanged(std::any_cast<ConvolverInfoEventArgs>(value));
        break;
    case DspHost::PrintfWriteOutputBuffer:
        emit logOutputReceived(std::any_cast<QString>(value));
        break;
    case DspHost::BenchmarkDone:
        emit benchmarkDone();
        break;
    default:
        break;
    }
}

Q_DECLARE_INTERFACE(IAudioService, "IAudioService")

#endif // IAUDIOSERVICE_H
