#ifndef LIVEPROG_CONTROL_H
#define LIVEPROG_CONTROL_H
#include "LiveprogCompletion.h"
#include <QObject>
#include <memory>
class LiveprogWorker;
/* Calls and lifetime belong to this QObject's control thread. The adapter is
 * nonowning and must outlive shutdown; no method belongs on the audio callback. */
class LiveprogControl : public QObject {
    Q_OBJECT
public:
    explicit LiveprogControl(JDSP_LiveprogAdapter *,QObject *parent=nullptr);
    ~LiveprogControl() override;
    quint64 requestReload(const QString &,bool configuredEnabled);
    quint64 requestParameter(const QString &,float);
    void requestEnabled(bool);
    void requestFrozen(bool);
    void requestVariables();
    void shutdown();
    bool active() const;
    std::vector<EelVariable> variables() const;
signals:
    void reloadSubmitted(LiveprogSubmission);
    void reloadStarted(quint64,QString);
    void reloadFinished(LiveprogCompletion);
    void parameterFinished(LiveprogParameterCompletion);
    void variablesReady(std::vector<EelVariable>);
private:
    friend class LiveprogWorker;
    struct Impl;
    std::unique_ptr<Impl> d;
    void deliverReload(quint64);
    void deliverParameter(quint64);
    void deliverVariables(std::vector<EelVariable>);
};
#endif
