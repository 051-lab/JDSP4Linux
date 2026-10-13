#include "LiveprogControl.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QStringDecoder>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <optional>

namespace {
template<class T> struct Outcome { T value;bool terminal=false;quint64 sourceRequestId=0; };
struct ControlState {
    QMutex identity;
    quint64 lastId=0,latest=0,publishedId=0;
    bool closed=false;
    std::map<quint64,Outcome<LiveprogCompletion>> reloads;
    std::map<quint64,Outcome<LiveprogParameterCompletion>> parameters;
    std::atomic<bool> loaded{false},configured{false};
    QString publishedPath;
};
struct Source {
    LiveprogCompletion value;
    bool configured=false,valid=true;
    LiveProgCandidate *candidate=nullptr;
    QElapsedTimer duration;
};
void captureError(Source &s,const QString &message) {
    s.valid=false;s.value.runtimeResult=LIVEPROG_RUNTIME_REJECTED;
    s.value.diagnostic.kind=LIVEPROG_DIAGNOSTIC_INVALID_ARGUMENT;
    s.value.diagnostic.loadResult=LIVEPROG_LOAD_INVALID_ARGUMENT;
    qstrncpy(s.value.diagnostic.message,message.toUtf8().constData(),sizeof(s.value.diagnostic.message));
}
}

class LiveprogWorker : public QObject {
public:
    LiveprogWorker(JDSP_LiveprogAdapter *a,LiveprogControl *o,std::shared_ptr<ControlState> s):adapter(a),owner(o),state(std::move(s)) {
        timer=new QTimer(this);timer->setSingleShot(true);timer->setInterval(5);
        connect(timer,&QTimer::timeout,this,[this]{pump();});
    }
    void submit(Source source) {
        source.duration.start();
        bool closed,obsolete;
        {
            QMutexLocker lock(&state->identity);
            closed=state->closed;obsolete=state->latest!=source.value.requestId;
        }
        // Reentrant reloadStarted can post newer B before outer A.
        // Completing obsolete A must leave the current pending request owned.
        if(closed || obsolete){
            complete(std::move(source),closed?LiveprogCompletion::Closed:LiveprogCompletion::Superseded,
                     closed?LIVEPROG_RUNTIME_CLOSED:LIVEPROG_RUNTIME_STALE);
            return;
        }
        if(pending)finish(LiveprogCompletion::Superseded,LIVEPROG_RUNTIME_STALE);
        pending=std::move(source);pump();
    }
    void command(std::function<bool()> f) { commands.push_back(std::move(f));pump(); }
    void parameter(LiveprogParameterCompletion value) {
        command([this,value]() mutable {
            auto result=JDSP_LiveprogSetParameter(adapter,value.name.toUtf8().constData(),value.value,&value.parameterResult);
            if(result==LIVEPROG_RUNTIME_BUSY)return false;
            value.runtimeResult=result;
            {QMutexLocker lock(&state->identity);auto &out=state->parameters.at(value.requestId);out={value,true,state->publishedId};}
            QMetaObject::invokeMethod(owner,[o=owner,id=value.requestId]{o->deliverParameter(id);},Qt::QueuedConnection);
            return true;
        });
    }
    void enabled(bool enabled) {
        command([this,enabled]{auto result=JDSP_LiveprogSetEnabled(adapter,enabled);
            if(result==LIVEPROG_RUNTIME_BUSY)return false;
            if(result==LIVEPROG_RUNTIME_OK){state->configured=enabled;if(pending)pending->configured=enabled;}
            return true;});
    }
    void frozen(bool frozen) {
        command([this,frozen]{return JDSP_LiveprogSetFrozen(adapter,frozen)!=LIVEPROG_RUNTIME_BUSY;});
    }
    void variables() {
        command([this]{
            size_t count=0;auto result=JDSP_LiveprogCopyVariables(adapter,nullptr,0,&count);
            if(result==LIVEPROG_RUNTIME_BUSY)return false;
            if(result!=LIVEPROG_RUNTIME_OK)return true;
            std::vector<LiveProgVariableSnapshot> entries(count);
            if(count)result=JDSP_LiveprogCopyVariables(adapter,entries.data(),entries.size(),&count);
            if(result==LIVEPROG_RUNTIME_BUSY || result==LIVEPROG_RUNTIME_REJECTED)return false;
            if(result!=LIVEPROG_RUNTIME_OK)return true;
            std::vector<EelVariable> owned;owned.reserve(count);
            for(const auto &entry:entries)owned.push_back({entry.name,entry.value,false});
            QMetaObject::invokeMethod(owner,[o=owner,v=std::move(owned)]() mutable{o->deliverVariables(std::move(v));},Qt::QueuedConnection);
            return true;
        });
    }
    void stop() {
        timer->stop();commands.clear();
        if(pending)finish(LiveprogCompletion::Closed,LIVEPROG_RUNTIME_CLOSED);
        JDSP_LiveprogReclaim(adapter,nullptr);
        QMutexLocker lock(&state->identity);
        for(auto &entry:state->parameters)if(!entry.second.terminal){entry.second.value.runtimeResult=LIVEPROG_RUNTIME_CLOSED;entry.second.terminal=true;}
    }
private:
    JDSP_LiveprogAdapter *adapter;
    LiveprogControl *owner;
    std::shared_ptr<ControlState> state;
    QTimer *timer;
    std::optional<Source> pending;
    std::deque<std::function<bool()>> commands;
    bool cancelled() {
        if(!pending)return false;
        bool closed,obsolete;
        {QMutexLocker lock(&state->identity);closed=state->closed;obsolete=state->latest!=pending->value.requestId;}
        if(closed || obsolete){finish(closed?LiveprogCompletion::Closed:LiveprogCompletion::Superseded,closed?LIVEPROG_RUNTIME_CLOSED:LIVEPROG_RUNTIME_STALE);return true;}
        return false;
    }
    void complete(Source source,LiveprogCompletion::Terminal terminal,int result) {
        auto value=std::move(source.value);
        value.terminal=terminal;value.runtimeResult=result;
        value.durationMs=source.duration.nsecsElapsed()/1e6;
        if(source.candidate)JDSP_LiveprogDiscard(adapter,&source.candidate);
        JDSP_LiveprogReclaim(adapter,nullptr);
        {QMutexLocker lock(&state->identity);state->reloads.at(value.requestId)={value,true};}
        QMetaObject::invokeMethod(owner,[o=owner,id=value.requestId]{o->deliverReload(id);},Qt::QueuedConnection);
    }
    void finish(LiveprogCompletion::Terminal terminal,int result) {
        Source source=std::move(*pending);
        pending.reset();
        complete(std::move(source),terminal,result);
    }
    void pump() {
        timer->stop();
        cancelled();
        {QMutexLocker lock(&state->identity);if(state->closed)return;}
        while(!commands.empty()){
            if(!commands.front()()){timer->start();return;}
            commands.pop_front();
        }
        if(!pending)return;
        if(!pending->valid){finish(LiveprogCompletion::Failed,pending->value.runtimeResult);return;}
        if(!pending->candidate){
            auto result=JDSP_LiveprogPrepare(adapter,pending->value.submittedSource.constData(),&pending->candidate,&pending->value.diagnostic);
            if(cancelled())return;
            if(result==LIVEPROG_RUNTIME_BUSY){timer->start();return;}
            if(result!=LIVEPROG_RUNTIME_OK){finish(LiveprogCompletion::Failed,result);return;}
        }
        LiveProgRuntimeResult result;
        bool closed,obsolete;
        { // This decision never waits on the native control lock or an audio reader.
            QMutexLocker lock(&state->identity);
            closed=state->closed;obsolete=state->latest!=pending->value.requestId;
            result=closed?LIVEPROG_RUNTIME_CLOSED:obsolete?LIVEPROG_RUNTIME_STALE:
                JDSP_LiveprogTryPublishConfigured(adapter,&pending->candidate,pending->configured);
            if(result==LIVEPROG_RUNTIME_OK){state->loaded=true;state->configured=pending->configured;state->publishedPath=pending->value.path;state->publishedId=pending->value.requestId;}
        }
        if(closed || obsolete){finish(closed?LiveprogCompletion::Closed:LiveprogCompletion::Superseded,result);return;}
        if(result==LIVEPROG_RUNTIME_BUSY){timer->start();return;}
        if(result==LIVEPROG_RUNTIME_STALE){JDSP_LiveprogDiscard(adapter,&pending->candidate);timer->start();return;}
        finish(result==LIVEPROG_RUNTIME_OK?LiveprogCompletion::Published:LiveprogCompletion::Failed,result);
    }
};

struct LiveprogControl::Impl {
    std::shared_ptr<ControlState> state=std::make_shared<ControlState>();
    QThread thread;
    LiveprogWorker *worker=nullptr;
    std::vector<EelVariable> snapshot;
    bool stopped=false;
};
LiveprogControl::LiveprogControl(JDSP_LiveprogAdapter *a,QObject *parent):QObject(parent),d(std::make_unique<Impl>()) {
    qRegisterMetaType<LiveprogSubmission>();qRegisterMetaType<LiveprogCompletion>();qRegisterMetaType<LiveprogParameterCompletion>();qRegisterMetaType<std::vector<EelVariable>>();
    d->worker=new LiveprogWorker(a,this,d->state);d->worker->moveToThread(&d->thread);
    connect(&d->thread,&QThread::finished,d->worker,&QObject::deleteLater);d->thread.start();
}
LiveprogControl::~LiveprogControl(){shutdown();}
quint64 LiveprogControl::requestReload(const QString &path,bool configured) {
    if(d->stopped)return 0;
    Source source;source.value.path=path;source.configured=configured;
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))captureError(source,QStringLiteral("Cannot open EEL file: ")+file.errorString());
    else {
        source.value.submittedSource=file.readAll();
        if(file.error()!=QFile::NoError)captureError(source,QStringLiteral("Cannot read EEL file: ")+file.errorString());
        else if(source.value.submittedSource.contains('\0'))captureError(source,QStringLiteral("EEL source contains NUL"));
        else {
            QStringDecoder decoder(QStringDecoder::Utf8,QStringDecoder::Flag::Stateless);
            const QString decoded=decoder(source.value.submittedSource);Q_UNUSED(decoded);
            if(decoder.hasError())captureError(source,QStringLiteral("EEL source is not valid UTF-8"));
        }
    }
    source.value.sourceSha256=QCryptographicHash::hash(source.value.submittedSource,QCryptographicHash::Sha256);
    quint64 id;
    {QMutexLocker lock(&d->state->identity);
        if(d->state->closed || d->state->lastId==std::numeric_limits<quint64>::max())return 0;
        id=++d->state->lastId;source.value.requestId=id;d->state->latest=id;
        d->state->reloads.emplace(id,Outcome<LiveprogCompletion>{source.value,false});
    }
    QPointer<LiveprogControl> guard(this);
    emit reloadSubmitted(LiveprogSubmission{id,source.value.sourceSha256,source.value.submittedSource,path});
    if(!guard || d->stopped)return id;
    emit reloadStarted(id,path);
    if(guard && !d->stopped)QMetaObject::invokeMethod(d->worker,[w=d->worker,s=std::move(source)]() mutable{w->submit(std::move(s));},Qt::QueuedConnection);
    return id;
}
quint64 LiveprogControl::requestParameter(const QString &name,float value) {
    if(d->stopped)return 0;
    LiveprogParameterCompletion result;result.name=name;result.value=value;
    {QMutexLocker lock(&d->state->identity);if(d->state->closed || d->state->lastId==std::numeric_limits<quint64>::max())return 0;
        result.requestId=++d->state->lastId;d->state->parameters.emplace(result.requestId,Outcome<LiveprogParameterCompletion>{result,false});}
    QMetaObject::invokeMethod(d->worker,[w=d->worker,result]{w->parameter(result);},Qt::QueuedConnection);return result.requestId;
}
void LiveprogControl::requestEnabled(bool b){if(!d->stopped)QMetaObject::invokeMethod(d->worker,[w=d->worker,b]{w->enabled(b);},Qt::QueuedConnection);}
void LiveprogControl::requestFrozen(bool b){if(!d->stopped)QMetaObject::invokeMethod(d->worker,[w=d->worker,b]{w->frozen(b);},Qt::QueuedConnection);}
void LiveprogControl::requestVariables(){if(!d->stopped)QMetaObject::invokeMethod(d->worker,[w=d->worker]{w->variables();},Qt::QueuedConnection);}
bool LiveprogControl::active() const{return d->state->loaded.load() && d->state->configured.load();}
std::vector<EelVariable> LiveprogControl::variables() const{return d->snapshot;}
void LiveprogControl::deliverReload(quint64 id) {
    LiveprogCompletion value;
    {QMutexLocker lock(&d->state->identity);auto found=d->state->reloads.find(id);if(found==d->state->reloads.end() || !found->second.terminal)return;
        value=std::move(found->second.value);d->state->reloads.erase(found);}
    emit reloadFinished(value);
}
void LiveprogControl::deliverParameter(quint64 id) {
    LiveprogParameterCompletion value;
    QString path;
    quint64 sourceId;
    {
        QMutexLocker lock(&d->state->identity);
        auto found=d->state->parameters.find(id);
        if(found==d->state->parameters.end() || !found->second.terminal)return;
        value=std::move(found->second.value);
        sourceId=found->second.sourceRequestId;
        d->state->parameters.erase(found);
        path=d->state->publishedPath;
    }
    QPointer<LiveprogControl> guard(this);
    emit parameterFinished(value);
    if(!guard || d->stopped || value.runtimeResult!=LIVEPROG_RUNTIME_OK ||
       value.parameterResult!=LIVEPROG_PARAMETER_RELOAD_REQUIRED)return;
    {
        QMutexLocker lock(&d->state->identity);
        // A fallback belongs to the program that produced this outcome.
        // Explicit selection before delivery or during the signal wins.
        if(!sourceId || d->state->publishedId!=sourceId || d->state->latest!=sourceId)return;
    }
    requestReload(path,d->state->configured.load());
}
void LiveprogControl::deliverVariables(std::vector<EelVariable> value) {
    if(d->stopped)return;
    d->snapshot=std::move(value);emit variablesReady(d->snapshot);
}
void LiveprogControl::shutdown() {
    if(d->stopped)return;
    d->stopped=true;
    {QMutexLocker lock(&d->state->identity);d->state->closed=true;}
    QMetaObject::invokeMethod(d->worker,[w=d->worker]{w->stop();},Qt::BlockingQueuedConnection);
    d->thread.quit();d->thread.wait();
    {QMutexLocker lock(&d->state->identity);for(auto &e:d->state->reloads)if(!e.second.terminal){e.second.value.terminal=LiveprogCompletion::Closed;e.second.value.runtimeResult=LIVEPROG_RUNTIME_CLOSED;e.second.terminal=true;}}
    std::vector<quint64> reloads,parameters;
    {QMutexLocker lock(&d->state->identity);for(const auto &e:d->state->reloads)reloads.push_back(e.first);for(const auto &e:d->state->parameters)parameters.push_back(e.first);}
    QPointer<LiveprogControl> guard(this);
    for(auto id:reloads){
        if(!guard)return;
        guard->deliverReload(id);
    }
    for(auto id:parameters){
        if(!guard)return;
        guard->deliverParameter(id);
    }
}
