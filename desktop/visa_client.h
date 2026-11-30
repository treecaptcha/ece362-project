#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <memory>
#include <optional>

enum class CaptureMode { Waveform, Protocol, Scope };

struct CaptureResult {
    QString resource;
    QJsonObject capture;
    QString error;
    int bytesSent = -1;
    QList<int> receivedValues;
};

class VisaClient {
public:
    VisaClient();
    ~VisaClient();

    // Call on the same worker thread. An empty resource searches the serial resources.
    CaptureResult fetch(const QString &resource, std::optional<CaptureMode> mode, QByteArray command);

private:
    struct CaptureSession;
    std::unique_ptr<CaptureSession> captureSession;
};
