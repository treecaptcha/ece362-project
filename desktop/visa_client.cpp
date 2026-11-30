#include "visa_client.h"

#include <QJsonDocument>
#include <QStringList>

#include <visa.h>

#include <stdexcept>

namespace {
constexpr auto AnalyzerId = "ECE362,RP2350-DIGITAL-ANALYZER,PROTOCOL,0.2";

struct VisaHandle {
    ViObject value = VI_NULL;
    VisaHandle() = default;
    VisaHandle(const VisaHandle &) = delete;
    VisaHandle &operator=(const VisaHandle &) = delete;
    ~VisaHandle() {
        if (value != VI_NULL)
            viClose(value);
    }
};

void check(ViStatus status, const char *operation) {
    if (status < VI_SUCCESS) {
        throw std::runtime_error(
            QString("%1 failed (VISA 0x%2)").arg(operation)
                .arg(static_cast<quint32>(status), 8, 16, QLatin1Char('0'))
                .toStdString());
    }
}

QStringList serialResources(ViSession manager) {
    VisaHandle findList;
    ViUInt32 count = 0;
    ViChar name[VI_FIND_BUFLEN] = {};
    const ViStatus status = viFindRsrc(manager, "ASRL?*::INSTR", &findList.value, &count, name);
    if (status == VI_ERROR_RSRC_NFOUND)
        return {};
    check(status, "VISA discovery");

    QStringList resources;
    for (ViUInt32 index = 0; index < count; ++index) {
        if (index != 0)
            check(viFindNext(findList.value, name), "VISA discovery");
        resources.append(QString::fromLatin1(name));
    }
    return resources;
}

void configure(ViSession session, ViAttrState timeout) {
    check(viSetAttribute(session, VI_ATTR_TMO_VALUE, timeout), "Set timeout");
    check(viSetAttribute(session, VI_ATTR_ASRL_FLOW_CNTRL, VI_ASRL_FLOW_NONE), "Disable flow control");
    check(viSetAttribute(session, VI_ATTR_ASRL_END_OUT, VI_ASRL_END_NONE), "Set write framing");
    check(viSetAttribute(session, VI_ATTR_TERMCHAR, '\n'), "Set newline");
    check(viSetAttribute(session, VI_ATTR_TERMCHAR_EN, VI_TRUE), "Enable newline termination");
    check(viSetAttribute(session, VI_ATTR_ASRL_END_IN, VI_ASRL_END_TERMCHAR), "Set read framing");
    check(viSetAttribute(session, VI_ATTR_ASRL_DTR_STATE, VI_STATE_ASSERTED), "Assert DTR");
}

QByteArray query(ViSession session, QByteArray command) {
    const auto separator = command.indexOf(' ');
    const auto operation = QByteArray("VISA read after ") + (separator < 0 ? command : command.left(separator));
    command.append('\n');
    ViUInt32 written = 0;
    const auto length = static_cast<ViUInt32>(command.size());
    while (written < length) {
        ViUInt32 count = 0;
        auto *data = reinterpret_cast<const ViByte *>(command.constData()) + written;
        check(viWrite(session, data, length - written, &count), "VISA write");
        if (count == 0)
            throw std::runtime_error("VISA write made no progress.");
        written += count;
    }

    ViByte bytes[4096];
    ViUInt32 received = 0;
    check(viRead(session, bytes, sizeof(bytes), &received), operation.constData());
    const QByteArray response(reinterpret_cast<const char *>(bytes), received);
    if (!response.endsWith('\n'))
        throw std::runtime_error("Incomplete reply from the analyzer.");
    return response.trimmed();
}

QJsonObject jsonReply(ViSession session, const QByteArray &command, const char *mode) {
    const auto response = query(session, command);
    if (response.startsWith("ERR "))
        throw std::runtime_error(response.constData());
    const auto reply = QJsonDocument::fromJson(response).object();
    if (reply.value("mode").toString() != QLatin1String(mode))
        throw std::runtime_error(QString("Unexpected reply to %1").arg(QString::fromLatin1(command)).toStdString());
    return reply;
}

void openVerified(ViSession manager, const QString &resource, ViAttrState timeout, VisaHandle &session) {
    const auto address = resource.toLatin1();
    check(viOpen(manager, address.constData(), VI_NO_LOCK, VI_TMO_IMMEDIATE, &session.value),
          "Open serial resource");
    configure(session.value, timeout);
    if (query(session.value, "*IDN?") != AnalyzerId)
        throw std::runtime_error("The VISA resource did not identify as the ECE362 analyzer.");
}
}

struct VisaClient::CaptureSession {
    explicit CaptureSession(CaptureMode captureMode) : mode(captureMode) {}
    CaptureMode mode;
    VisaHandle manager;
    VisaHandle device;
};

VisaClient::VisaClient() = default;
VisaClient::~VisaClient() = default;

CaptureResult VisaClient::fetch(const QString &resource, std::optional<CaptureMode> mode, QByteArray command) {
    CaptureResult result;
    const bool scopeRequest = mode == CaptureMode::Scope;
    const bool sessionRequest = scopeRequest || mode == CaptureMode::Protocol || command == "STOP";
    try {
        if (sessionRequest) {
            result.resource = resource;
            if (command.startsWith("START ") || (scopeRequest && !captureSession)) {
                captureSession.reset();
                captureSession = std::make_unique<CaptureSession>(*mode);
                check(viOpenDefaultRM(&captureSession->manager.value), "Open VISA resource manager");
                openVerified(captureSession->manager.value, resource, 2000, captureSession->device);
            }
            if (!captureSession) {
                if (command == "STOP")
                    return result;
                throw std::runtime_error("The VISA capture session is closed. Start a new capture.");
            }
            if (command == "STOP") {
                if (captureSession->mode == CaptureMode::Protocol && query(captureSession->device.value, command) != "OK")
                    throw std::runtime_error("The analyzer did not acknowledge Stop.");
                captureSession.reset();
            } else {
                result.capture = jsonReply(captureSession->device.value, command, scopeRequest ? "scope" : "protocol");
            }
            return result;
        }

        VisaHandle manager;
        check(viOpenDefaultRM(&manager.value), "Open VISA resource manager");

        const bool automatic = resource.isEmpty();
        const auto resources = automatic ? serialResources(manager.value) : QStringList{resource};
        for (const auto &candidate : resources) {
            VisaHandle session;
            try {
                openVerified(manager.value, candidate, automatic ? 500 : 2000, session);
            } catch (const std::runtime_error &) {
                if (!automatic)
                    throw;
                continue;
            }

            result.resource = candidate;
            if (!mode && command.isEmpty())
                return result;
            check(viSetAttribute(session.value, VI_ATTR_TMO_VALUE, 2000), "Set capture timeout");
            if (!mode) {
                const auto reply = query(session.value, command);
                const auto fields = reply.split(' ');
                bool validCount = false;
                result.bytesSent = fields.value(1).toInt(&validCount);
                if (fields.value(0) != "OK" || !validCount || result.bytesSent < 0 ||
                    result.bytesSent > 16 || fields.size() > 18)
                    throw std::runtime_error(QString("Transfer rejected: %1").arg(QString::fromLatin1(reply)).toStdString());
                for (qsizetype index = 2; index < fields.size(); ++index) {
                    const auto &field = fields.at(index);
                    bool validHex = false;
                    const unsigned int value = field.toUInt(&validHex, 16);
                    if (!validHex || field.isEmpty() || field.size() > 4 ||
                        QByteArray::number(value, 16).rightJustified(field.size(), '0') != field.toLower())
                        throw std::runtime_error("Malformed readback from the analyzer.");
                    result.receivedValues.append(static_cast<int>(value));
                }
                return result;
            }
            result.capture = jsonReply(session.value, "WAVEFORM?", "waveform");
            return result;
        }

        result.error = resources.isEmpty() ? "No VISA serial resources found."
                                           : "The analyzer did not answer on any VISA serial resource.";
    } catch (const std::exception &error) {
        if (sessionRequest)
            captureSession.reset();
        result.error = QString::fromUtf8(error.what());
    }
    return result;
}
