#ifndef LIVEPROG_COMPLETION_H
#define LIVEPROG_COMPLETION_H
#include "LiveprogLinuxAdapter.h"
#include "EelVariable.h"
#include <QByteArray>
#include <QMetaType>
#include <QString>
#include <vector>
struct LiveprogSubmission {
    quint64 requestId=0;
    QByteArray sourceSha256,submittedSource;
    QString path;
};
struct LiveprogCompletion {
    enum Terminal { Published, Failed, Superseded, Closed };
    quint64 requestId=0;
    QByteArray sourceSha256,submittedSource;
    QString path;
    Terminal terminal=Failed;
    int runtimeResult=LIVEPROG_RUNTIME_INVALID;
    LiveProgDiagnostic diagnostic{};
    double durationMs=0;
};
struct LiveprogParameterCompletion {
    quint64 requestId=0;
    QString name;
    float value=0;
    int runtimeResult=LIVEPROG_RUNTIME_INVALID;
    LiveProgParameterResult parameterResult=LIVEPROG_PARAMETER_REJECTED;
};
Q_DECLARE_METATYPE(LiveprogSubmission)
Q_DECLARE_METATYPE(LiveprogCompletion)
Q_DECLARE_METATYPE(LiveprogParameterCompletion)
Q_DECLARE_METATYPE(std::vector<EelVariable>)
#endif
