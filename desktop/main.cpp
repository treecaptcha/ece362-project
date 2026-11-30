#include "visa_client.h"
#include "scope_view.h"

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <array>
#include <cmath>

namespace {
constexpr int WaveformTab = 0;
constexpr int ProtocolTab = 1;
constexpr int ScopeTab = 2;
constexpr int ConnectionTab = 3;
constexpr int UartPage = 0;
constexpr int I2cPage = 1;
constexpr int SpiPage = 2;

QString timestamp(double ticks, double rate) {
    return QString::number(ticks * 1e6 / rate, 'g', 6) + QStringLiteral(" µs");
}

QString consoleTimestamp(qint64 milliseconds) {
    return QStringLiteral("%1:%2.%3")
        .arg(milliseconds / 60000, 2, 10, QLatin1Char('0'))
        .arg(milliseconds / 1000 % 60, 2, 10, QLatin1Char('0'))
        .arg(milliseconds % 1000, 3, 10, QLatin1Char('0'));
}

QString formatProtocolValue(int value, int format, int bits = 8) {
    const auto hex = QStringLiteral("%1").arg(value, (bits + 3) / 4, 16, QLatin1Char('0')).toUpper();
    if (format == 0)
        return hex;
    if (format == 1)
        return QStringLiteral("%1").arg(value, bits, 2, QLatin1Char('0'));
    if (bits > 8)
        return QStringLiteral("\\u") + QStringLiteral("%1").arg(value, 4, 16, QLatin1Char('0')).toUpper();
    if (value >= 0x20 && value <= 0x7e && value != '\\')
        return QChar(static_cast<char>(value));
    return value == '\\' ? QStringLiteral("\\\\") : QStringLiteral("\\x") + hex;
}

class WaveformView final : public QWidget {
public:
    void setCapture(const QJsonObject &waveform) {
        capture = waveform;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor("#141d26"));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QColor("#c4d3df"));

        const auto initial = capture.value("initial").toObject();
        const double end = capture.value("end_tick").toDouble();
        const double rate = capture.value("tick_hz").toDouble();
        if (initial.isEmpty() || end <= 0 || rate <= 0) {
            painter.drawText(rect(), Qt::AlignCenter, tr("No waveform loaded"));
            return;
        }

        const QRectF plot = QRectF(rect()).adjusted(82, 22, -35, -40);
        if (plot.width() <= 0 || plot.height() <= 0)
            return;

        for (int division = 0; division <= 5; ++division) {
            const double fraction = division / 5.0;
            const double x = plot.left() + fraction * plot.width();
            painter.setPen(QColor("#30414f"));
            painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            painter.setPen(QColor("#c4d3df"));
            painter.drawText(QRectF(x - 31, plot.bottom() + 8, 62, 20),
                             Qt::AlignCenter, timestamp(end * fraction, rate));
        }

        QMap<int, bool> channels;
        for (auto it = initial.begin(); it != initial.end(); ++it)
            channels.insert(it.key().toInt(), it.value().toInt() != 0);

        const auto edges = capture.value("edges").toArray();
        const double lane = plot.height() / channels.size();
        const std::array<QColor, 4> colors = {QColor("#63e1b0"), QColor("#70b9ff"),
                                             QColor("#ffd782"), QColor("#d1aaff")};
        int row = 0;
        for (auto channel = channels.cbegin(); channel != channels.cend(); ++channel, ++row) {
            const double center = plot.top() + (row + 0.5) * lane;
            const auto y = [center, lane](bool high) { return center + (high ? -0.23 : 0.23) * lane; };
            painter.setPen(QColor("#c4d3df"));
            painter.drawText(QRectF(10, center - 10, 62, 20), Qt::AlignVCenter | Qt::AlignRight,
                             QStringLiteral("GPIO %1").arg(channel.key()));

            painter.setPen(QPen(colors[row % colors.size()], 2));
            bool level = channel.value();
            double previousX = plot.left();
            for (const auto &event : edges) {
                const auto edge = event.toArray();
                if (edge.size() != 3 || edge.at(1).toInt() != channel.key())
                    continue;
                const double x = plot.left() + edge.at(0).toDouble() / end * plot.width();
                if (x < previousX || x > plot.right())
                    continue;
                const bool next = edge.at(2).toInt() != 0;
                painter.drawLine(QPointF(previousX, y(level)), QPointF(x, y(level)));
                painter.drawLine(QPointF(x, y(level)), QPointF(x, y(next)));
                previousX = x;
                level = next;
            }
            painter.drawLine(QPointF(previousX, y(level)), QPointF(plot.right(), y(level)));
        }
    }

private:
    QJsonObject capture;
};

class AnalyzerWindow final : public QWidget {
public:
    AnalyzerWindow() {
        setWindowTitle(tr("ECE362 Digital Logic Analyzer"));
        resize(880, 520);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 16, 16, 16);
        auto *connectionPage = new QWidget;
        auto *connectionLayout = new QVBoxLayout(connectionPage);
        auto *controls = new QHBoxLayout;
        auto *resourceLabel = new QLabel(tr("&VISA resource"));
        resourceLabel->setBuddy(&resource);
        resource.setPlaceholderText(tr("Auto-detect when blank"));
        controls->addWidget(resourceLabel);
        controls->addWidget(&resource, 1);
        controls->addWidget(&detect);
        controls->addWidget(&connectButton);
        connectionLayout->addLayout(controls);
        connectionLayout->addWidget(&selectedResource);
        connectionLayout->addStretch();

        protocolConsole.setReadOnly(true);
        protocolConsole.setLineWrapMode(QPlainTextEdit::NoWrap);
        protocolConsole.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        protocolConsole.setPlaceholderText(tr("No protocol capture loaded"));

        auto *consoleHeader = new QHBoxLayout(&protocolHeader);
        consoleHeader->setContentsMargins(0, 0, 0, 0);
        auto *formatLabel = new QLabel(tr("&Display as"));
        formatLabel->setBuddy(&protocolFormat);
        protocolFormat.addItems({tr("Hex"), tr("Binary"), tr("ASCII")});
        consoleHeader->addWidget(&protocolDetails, 1);
        consoleHeader->addWidget(formatLabel);
        consoleHeader->addWidget(&protocolFormat);

        auto *protocolPage = new QWidget;
        auto *protocolLayout = new QVBoxLayout(protocolPage);
        auto *selectorRow = new QHBoxLayout;
        auto *selectorLabel = new QLabel(tr("&Protocol"));
        selectorLabel->setBuddy(&protocolSelector);
        protocolSelector.addItems({tr("UART"), tr("I²C"), tr("SPI")});
        selectorRow->addWidget(selectorLabel);
        selectorRow->addWidget(&protocolSelector);
        auto *roleLabel = new QLabel(tr("&Role"));
        roleLabel->setBuddy(&protocolRole);
        protocolRole.addItems({tr("Spy"), tr("Peer")});
        selectorRow->addWidget(roleLabel);
        selectorRow->addWidget(&protocolRole);
        selectorRow->addStretch();
        protocolLayout->addLayout(selectorRow);
        buildProtocolSettings();
        protocolLayout->addWidget(&protocolSettings);
        protocolHint.setWordWrap(true);
        protocolLayout->addWidget(&protocolHint);
        protocolLayout->addWidget(&protocolHeader);
        protocolLayout->addWidget(&protocolConsole, 1);
        auto *transmitLayout = new QVBoxLayout(&transmitControls);
        transmitLayout->setContentsMargins(0, 0, 0, 0);
        auto *clockRow = new QHBoxLayout(&masterClockControls);
        clockRow->setContentsMargins(0, 0, 0, 0);
        clockRow->addWidget(new QLabel(tr("Bus clock")));
        for (auto *clock : {&i2cClock, &spiClock}) {
            clock->setRange(10, clock == &i2cClock ? 400 : 10000);
            clock->setSuffix(tr(" kHz"));
            clock->setValue(100);
            clockRow->addWidget(clock);
        }
        clockRow->addStretch();
        transmitLayout->addWidget(&masterClockControls);
        auto *sendRow = new QHBoxLayout;
        auto *addressRow = new QHBoxLayout(&i2cTarget);
        addressRow->setContentsMargins(0, 0, 0, 0);
        auto *addressLabel = new QLabel(tr("I²C &address"));
        addressLabel->setBuddy(&i2cAddress);
        i2cAddress.setRange(0x08, 0x77);
        i2cAddress.setDisplayIntegerBase(16);
        i2cAddress.setPrefix(QStringLiteral("0x"));
        i2cAddress.setValue(0x50);
        addressRow->addWidget(addressLabel);
        addressRow->addWidget(&i2cAddress);
        auto *readLabel = new QLabel(tr("&Read bytes"));
        readLabel->setBuddy(&i2cReadLength);
        i2cReadLength.setRange(0, 16);
        addressRow->addWidget(readLabel);
        addressRow->addWidget(&i2cReadLength);
        payloadLabel.setText(tr("He&x bytes"));
        payloadLabel.setBuddy(&transmitData);
        transmitData.setPlaceholderText(tr("AA 01 22"));
        sendRow->addWidget(&i2cTarget);
        sendRow->addWidget(&payloadLabel);
        sendRow->addWidget(&transmitData, 1);
        sendRow->addWidget(&send);
        transmitLayout->addLayout(sendRow);
        protocolLayout->addWidget(&transmitControls);

        auto *scopePage = new QWidget;
        auto *scopeLayout = new QVBoxLayout(scopePage);
        auto *scopeControls = new QHBoxLayout;
        auto *scopeRateLabel = new QLabel(tr("Sample &rate"));
        scopeRateLabel->setBuddy(&scopeRate);
        scopeRate.setRange(1, 500);
        scopeRate.setValue(20);
        scopeRate.setSuffix(tr(" kS/s"));
        scopeControls->addWidget(scopeRateLabel);
        scopeControls->addWidget(&scopeRate);
        scopeControls->addWidget(new QLabel(tr("%1 samples per trace").arg(ScopeView::SamplesPerTrace)));
        scopeControls->addStretch();
        scopeControls->addWidget(new QLabel(tr("ADC0 · J13 pin 1 · 0–3.3 V nominal")));
        scopeLayout->addLayout(scopeControls);
        scopeLayout->addWidget(&scope, 1);

        tabs.addTab(&waveform, tr("Waveform"));
        tabs.addTab(protocolPage, tr("Protocol"));
        tabs.addTab(scopePage, tr("Scope"));
        tabs.addTab(connectionPage, tr("Connection"));
        layout->addWidget(&tabs, 1);
        auto *captureControls = new QHBoxLayout;
        captureControls->addStretch();
        captureControls->addWidget(&clear);
        captureControls->addWidget(&toggleCapture);
        layout->addLayout(captureControls);
        status.setWordWrap(true);
        layout->addWidget(&status);

        captureTimer.setSingleShot(true);
        protocolRenderTimer.setSingleShot(true);
        protocolRenderTimer.setInterval(80);
        visaWorker.setMaxThreadCount(1);
        visaWorker.setExpiryTimeout(-1);
        connect(&protocolRenderTimer, &QTimer::timeout, this, [this] { renderProtocolConsole(); });
        connect(&protocolSelector, &QComboBox::currentIndexChanged, this, [this](int index) {
            protocolRole.setCurrentIndex(0);
            protocolRole.setItemText(1, index == UartPage ? tr("Peer") : tr("Master"));
            clearCapture(ProtocolTab);
            updateProtocolControls();
        });
        connect(&protocolRole, &QComboBox::currentIndexChanged, this, [this] {
            updateProtocolControls();
            renderProtocolConsole();
        });
        connect(&send, &QPushButton::clicked, this, [this] { sendBytes(); });
        connect(&transmitData, &QLineEdit::returnPressed, &send, &QPushButton::click);
        connect(&protocolFormat, &QComboBox::currentIndexChanged, this, [this] { renderProtocolConsole(); });
        connect(&tabs, &QTabWidget::currentChanged, this, [this] { updateProtocolControls(); });
        connect(&detect, &QPushButton::clicked, this, [this] { fetch({}, std::nullopt); });
        connect(&connectButton, &QPushButton::clicked, this, [this] {
            fetch(resource.text().trimmed(), std::nullopt);
        });
        connect(&toggleCapture, &QPushButton::clicked, this, [this] {
            if (activeMode) {
                stopPending = activeMode != CaptureMode::Waveform;
                stopCapture();
                if (stopPending && !busy)
                    requestCaptureStop();
                else
                    status.setText(stopPending ? tr("Stopping capture…") : tr("Capture stopped."));
                return;
            }
            const int tab = tabs.currentIndex();
            activeMode = tab == ScopeTab ? CaptureMode::Scope
                       : tab == WaveformTab ? CaptureMode::Waveform : CaptureMode::Protocol;
            protocolStarting = activeMode == CaptureMode::Protocol;
            if (protocolStarting)
                clearCapture(ProtocolTab);
            lastSnapshot = {};
            updateProtocolControls();
            status.setText(tr("Running on %1…").arg(loadedResource));
            fetch(loadedResource, activeMode);
        });
        connect(&clear, &QPushButton::clicked, this, [this] { clearCapture(tabs.currentIndex()); });
        connect(&captureTimer, &QTimer::timeout, this, [this] { fetch(loadedResource, activeMode); });
        connect(&resource, &QLineEdit::returnPressed, &connectButton, &QPushButton::click);
        connect(&watcher, &QFutureWatcher<CaptureResult>::finished, this, [this] { showResult(); });
        updateProtocolControls();
        QTimer::singleShot(0, this, [this] { fetch({}, std::nullopt); });
    }

    ~AnalyzerWindow() override {
        // Removing child widgets during destruction can change the current tab.
        tabs.blockSignals(true);
        captureTimer.stop();
        visaWorker.start([this] {
            visaClient.fetch(loadedResource, std::nullopt, "STOP");
        });
        visaWorker.waitForDone();
    }

private:
    struct Transmission {
        qint64 milliseconds;
        QList<int> payload;
        std::optional<int> address;
        int wordBits;
        QList<int> readback;
    };

    void buildProtocolSettings() {
        const auto choices = [](const QStringList &items, int index = 0) {
            auto *box = new QComboBox;
            box->addItems(items);
            box->setCurrentIndex(index);
            return box;
        };
        const auto addPage = [this](std::initializer_list<std::pair<QString, QWidget *>> fields) {
            auto *page = new QWidget;
            auto *form = new QGridLayout(page);
            form->setContentsMargins(0, 0, 0, 0);
            form->setColumnStretch(1, 1);
            form->setColumnStretch(3, 1);
            int index = 0;
            for (const auto &[name, field] : fields) {
                auto *label = new QLabel(name);
                label->setBuddy(field);
                const int column = (index % 2) * 2;
                form->addWidget(label, index / 2, column);
                form->addWidget(field, index / 2, column + 1);
                ++index;
            }
            protocolSettings.addWidget(page);
        };

        uartBaud = new QSpinBox;
        uartBaud->setRange(1200, 999999);
        uartBaud->setValue(115200);
        uartBits = choices({"5", "6", "7", "8"}, 3);
        uartParity = choices({tr("None"), tr("Even"), tr("Odd")});
        uartStops = choices({"1", "2"});
        addPage({{tr("Baud rate"), uartBaud}, {tr("Data bits"), uartBits},
                 {tr("Parity"), uartParity}, {tr("Stop bits"), uartStops}});
        addPage({});

        spiPolarity = choices({tr("0 · Idle low"), tr("1 · Idle high")});
        spiPhase = choices({tr("0 · First edge"), tr("1 · Second edge")});
        spiOrder = choices({tr("MSB first"), tr("LSB first")});
        spiWordSize = new QSpinBox;
        spiWordSize->setRange(4, 16);
        spiWordSize->setValue(8);
        addPage({{tr("Clock polarity (CPOL)"), spiPolarity}, {tr("Clock phase (CPHA)"), spiPhase},
                 {tr("Bit order"), spiOrder}, {tr("Bits per word"), spiWordSize}});
    }

    void updateProtocolControls() {
        const int selected = protocolSelector.currentIndex();
        const bool uart = selected == UartPage;
        const bool transmitting = protocolRole.currentIndex() == 1;
        protocolSettings.setCurrentIndex(selected);
        protocolSettings.setVisible(selected != I2cPage);
        protocolHint.setText(transmitting
            ? (uart ? tr("Stop receiving before sending UART bytes.")
                    : selected == I2cPage ? tr("Set Read bytes above zero to read. Leave hex bytes blank for a read-only transfer.")
                                         : tr("Each transmitted word clocks in one word from MISO."))
            : tr("Spy mode monitors the bus without driving it."));
        const bool canListen = !transmitting || uart;
        const int tab = tabs.currentIndex();
        const bool running = activeMode.has_value();
        const bool captureTab = tab != ConnectionTab;
        clear.setVisible(captureTab);
        toggleCapture.setVisible(captureTab);
        toggleCapture.setText(running ? tr("Stop") : tr("Start"));
        toggleCapture.setEnabled(running || (!busy && !loadedResource.isEmpty() &&
                                             (tab == WaveformTab || tab == ScopeTab ||
                                              (tab == ProtocolTab && canListen))));
        scopeRate.setEnabled(activeMode == CaptureMode::Scope || (!running && !busy));
        detect.setEnabled(!busy);
        connectButton.setEnabled(!busy);
        protocolSelector.setEnabled(!running && !busy);
        protocolRole.setEnabled(!running && !busy);
        protocolSettings.setEnabled(!running && !busy);
        transmitControls.setVisible(transmitting);
        masterClockControls.setVisible(!uart);
        i2cClock.setVisible(selected == I2cPage);
        spiClock.setVisible(selected == SpiPage);
        i2cTarget.setVisible(selected == I2cPage);
        send.setText(uart ? tr("Send") : tr("Transfer"));
        payloadLabel.setText(selected == SpiPage ? tr("He&x words") : tr("He&x bytes"));
        transmitData.setPlaceholderText(selected == SpiPage ? tr("1 02 A") : tr("AA 01 22"));
        send.setEnabled(transmitting && !busy && !running && !loadedResource.isEmpty());
        for (int index = 0; index < tabs.count(); ++index)
            tabs.setTabEnabled(index, !running || index == tab);
    }

    void clearCapture(int tab) {
        if (tab == WaveformTab) {
            waveform.setCapture({});
        } else if (tab == ScopeTab) {
            scope.setCapture({});
        } else {
            protocolRenderTimer.stop();
            protocolCapture = {};
            transmissions.clear();
            consoleClock.invalidate();
            droppedRecords = 0;
            protocolConsole.clear();
            protocolDetails.clear();
        }
    }

    void stopCapture() {
        captureTimer.stop();
        activeMode.reset();
        updateProtocolControls();
    }

    QByteArray busConfiguration() const {
        switch (protocolSelector.currentIndex()) {
        case UartPage:
            return "UART " + QByteArray::number(uartBaud->value()) + ' ' +
                   QByteArray::number(5 + uartBits->currentIndex()) + ' ' +
                   "NEO"[uartParity->currentIndex()] + ' ' + QByteArray::number(1 + uartStops->currentIndex());
        case SpiPage:
            return "SPI " + QByteArray::number(spiPolarity->currentIndex()) + ' ' +
                   QByteArray::number(spiPhase->currentIndex()) + ' ' + "ML"[spiOrder->currentIndex()] +
                   " W" + QByteArray::number(spiWordSize->value());
        default:
            return "I2C";
        }
    }

    void requestCaptureStop() {
        stopPending = false;
        stopRequest = true;
        fetch(loadedResource, std::nullopt, "STOP");
    }

    void sendBytes() {
        static const QRegularExpression hexValue(QStringLiteral("^[0-9A-Fa-f]{1,4}$"));
        const QString payload = transmitData.text().simplified();
        const int selected = protocolSelector.currentIndex();
        const bool spi = selected == SpiPage;
        const int width = spi ? spiWordSize->value() : 8;
        const int readLength = selected == I2cPage ? i2cReadLength.value() : 0;
        const auto tokens = payload.split(' ', Qt::SkipEmptyParts);
        QList<int> values;
        for (const auto &token : tokens) {
            const int value = token.toInt(nullptr, 16);
            if (!hexValue.match(token).hasMatch() || (!spi && token.size() != 2) || value >= (1 << width))
                break;
            values.append(value);
        }
        if (values.size() != tokens.size() || values.size() > 16 || (values.isEmpty() && !readLength)) {
            status.setText(spi ? tr("Enter 1 to 16 hex words that fit in %1 bits, separated by spaces.").arg(width)
                               : tr("Enter up to 16 two-digit hex bytes separated by spaces, or specify a read length."));
            transmitData.setFocus();
            return;
        }
        QByteArray command = "SEND " + busConfiguration();
        if (selected != UartPage) {
            const int clockHz = 1000 * (selected == I2cPage ? i2cClock.value() : spiClock.value());
            command = "TRANSFER " + QByteArray::number(clockHz) + ' ' +
                      QByteArray::number(readLength) + ' ' + busConfiguration();
        }
        std::optional<int> address;
        if (selected == I2cPage) {
            address = i2cAddress.value();
            command += ' ' + QByteArray::number(*address, 16).rightJustified(2, '0');
        }
        if (!consoleClock.isValid())
            consoleClock.start();
        pendingTransmission = {consoleClock.elapsed(), values, address, width, {}};
        expectedReadLength = selected == SpiPage ? pendingTransmission.payload.size() : readLength;
        if (!payload.isEmpty())
            command += ' ' + payload.toLatin1();
        fetch(loadedResource, std::nullopt, command);
    }

    void fetch(QString address, std::optional<CaptureMode> mode, QByteArray command = {}) {
        if (busy)
            return;
        busy = true;
        captureRequest = mode.has_value();
        if (!captureRequest) {
            tabs.setEnabled(false);
            status.setText(stopRequest ? tr("Stopping capture…")
                           : !command.isEmpty() ? tr("Sending bytes to %1…").arg(address)
                           : address.isEmpty() ? tr("Searching VISA serial resources…")
                                               : tr("Checking %1…").arg(address));
        } else if (mode == CaptureMode::Protocol) {
            command = protocolStarting ? "START " + busConfiguration() : QByteArray("PROTOCOL?");
            protocolStarting = false;
        } else if (mode == CaptureMode::Scope) {
            command = "SCOPE? " + QByteArray::number(1000 * scopeRate.value());
        }
        updateProtocolControls();
        watcher.setFuture(QtConcurrent::run(&visaWorker, [this, address, mode, command] {
            return visaClient.fetch(address, mode, command);
        }));
    }

    void showResult() {
        const auto result = watcher.result();
        busy = false;
        tabs.setEnabled(true);
        if (stopPending) {
            requestCaptureStop();
            return;
        }
        if (stopRequest) {
            stopRequest = false;
            status.setText(result.error.isEmpty() ? tr("Capture stopped.") : result.error);
            updateProtocolControls();
            return;
        }
        if (captureRequest && !activeMode) {
            updateProtocolControls();
            return;
        }
        if (!result.error.isEmpty()) {
            if (captureRequest)
                stopCapture();
            if (loadedResource.isEmpty())
                tabs.setCurrentIndex(ConnectionTab);
            status.setText(result.error);
            updateProtocolControls();
            return;
        }

        if (loadedResource != result.resource) {
            clearCapture(WaveformTab);
            clearCapture(ProtocolTab);
            clearCapture(ScopeTab);
            loadedResource = result.resource;
            selectedResource.setText(tr("Selected analyzer: %1").arg(loadedResource));
        }
        resource.setText(result.resource);
        updateProtocolControls();

        if (result.bytesSent >= 0) {
            if (result.bytesSent != pendingTransmission.payload.size() ||
                result.receivedValues.size() != expectedReadLength) {
                status.setText(tr("The analyzer returned an unexpected transfer length."));
                return;
            }
            for (int value : result.receivedValues) {
                if (value >= (1 << pendingTransmission.wordBits)) {
                    status.setText(tr("Readback exceeds the selected word size."));
                    return;
                }
            }
            pendingTransmission.readback = result.receivedValues;
            transmissions.append(pendingTransmission);
            if (transmissions.size() > 256)
                transmissions.removeFirst();
            renderProtocolConsole();
            status.setText(tr("Transfer complete · %1 written · %2 read")
                               .arg(result.bytesSent).arg(result.receivedValues.size()));
            return;
        }
        if (!captureRequest) {
            status.setText(tr("Analyzer verified on %1.").arg(result.resource));
            return;
        }

        if (activeMode == CaptureMode::Scope) {
            const double rate = result.capture.value("sample_hz").toDouble();
            scope.setCapture(result.capture);
            status.setText(tr("Running on %1 · %2 kS/s · %3 ms across the trace")
                               .arg(result.resource)
                               .arg(rate / 1000.0, 0, 'g', 5)
                               .arg(ScopeView::spanMilliseconds(rate), 0, 'g', 5));
            captureTimer.start(100);
            return;
        }

        if (activeMode == CaptureMode::Waveform) {
            captureTimer.start(500);
            if (result.capture == lastSnapshot)
                return;
            lastSnapshot = result.capture;
            waveform.setCapture(result.capture);
            status.setText(tr("Running on %1 · Mock waveform · %2 edges")
                               .arg(result.resource)
                               .arg(result.capture.value("edges").toArray().size()));
            return;
        }

        captureTimer.start(result.capture.value("more").toBool() ? 0 : 25);
        const auto incoming = result.capture.value("records").toArray();
        droppedRecords += result.capture.value("dropped").toInteger();
        if (!incoming.isEmpty()) {
            auto records = protocolCapture.value("records").toArray();
            for (const auto &record : incoming)
                records.append(record);
            while (records.size() > 4096)
                records.removeFirst();
            protocolCapture = result.capture;
            protocolCapture.insert("records", records);
            if (!protocolRenderTimer.isActive())
                protocolRenderTimer.start();
        }
        const auto protocol = result.capture.value("protocol").toString();
        protocolDetails.setText(protocol == "UART"
            ? tr("UART · GPIO %1 · %2 baud").arg(result.capture.value("gpio").toInt())
                                           .arg(result.capture.value("baud").toInt())
            : protocol == "SPI" ? tr("SPI · %1 bits per word").arg(result.capture.value("word_bits").toInt(8))
                                : protocol);
        status.setText(tr("Running on %1 · %2 · %3 buffered · %4 dropped on device")
                           .arg(result.resource)
                           .arg(protocol)
                           .arg(protocolCapture.value("records").toArray().size())
                           .arg(droppedRecords));
    }

    void renderProtocolConsole() {
        protocolRenderTimer.stop();
        const int format = protocolFormat.currentIndex();
        const double rate = protocolCapture.value("tick_hz").toDouble();
        const int width = qBound(4, protocolCapture.value("word_bits").toInt(8), 16);
        const bool master = protocolSelector.currentIndex() != UartPage && protocolRole.currentIndex() == 1;
        const auto records = !master && rate > 0 && std::isfinite(rate)
            ? protocolCapture.value("records").toArray() : QJsonArray{};
        QString output;
        qint64 previousMillis = -1;
        for (const auto &item : records) {
            const auto record = item.toObject();
            const int value = record.value("value").toInt(-2);
            const auto recordStatus = record.value("status").toString();
            const double millis = record.value("start_tick").toDouble(-1) * 1000 / rate;
            if (value < -1 || value >= (1 << width) || !std::isfinite(millis) || millis < 0 || millis >= 0x1p63)
                continue;
            const auto currentMillis = static_cast<qint64>(millis);
            if (currentMillis != previousMillis) {
                if (!output.isEmpty())
                    output += QLatin1Char('\n');
                output += consoleTimestamp(currentMillis) + QStringLiteral(": ");
                previousMillis = currentMillis;
            } else if (format != 2 || value == -1) {
                output += QLatin1Char(' ');
            }

            if (value == -1) {
                output += QStringLiteral("[%1]").arg(recordStatus);
                continue;
            }
            output += formatProtocolValue(value, format, width);
            if (!recordStatus.isEmpty() && recordStatus != "ok")
                output += QStringLiteral(" [%1]").arg(recordStatus);
        }
        if (protocolRole.currentIndex() == 1) {
            for (const auto &transmission : transmissions) {
                const auto append = [&](const QList<int> &values, const QString &direction) {
                    if (values.isEmpty())
                        return;
                    if (!output.isEmpty())
                        output += QLatin1Char('\n');
                    output += consoleTimestamp(transmission.milliseconds) + QStringLiteral(": ") + direction + ' ';
                    if (transmission.address)
                        output += QStringLiteral("0x") + formatProtocolValue(*transmission.address, 0) + ' ';
                    for (qsizetype index = 0; index < values.size(); ++index) {
                        if (index > 0 && format != 2)
                            output += QLatin1Char(' ');
                        output += formatProtocolValue(values.at(index), format, transmission.wordBits);
                    }
                };
                append(transmission.payload, QStringLiteral("TX"));
                append(transmission.readback, QStringLiteral("RX"));
            }
        }
        protocolConsole.setPlainText(output);
    }

    QString loadedResource;
    bool busy = false;
    bool captureRequest = false;
    bool protocolStarting = false;
    bool stopPending = false;
    bool stopRequest = false;
    std::optional<CaptureMode> activeMode;
    QJsonObject lastSnapshot;
    QTabWidget tabs;
    QLineEdit resource;
    QPushButton detect{tr("Auto-detect")};
    QPushButton connectButton{tr("Connect")};
    QLabel selectedResource{tr("No analyzer selected")};
    QPushButton clear{tr("Clear")};
    QPushButton toggleCapture{tr("Start")};
    WaveformView waveform;
    ScopeView scope;
    QSpinBox scopeRate;
    QComboBox protocolSelector;
    QComboBox protocolRole;
    QStackedWidget protocolSettings;
    QSpinBox *uartBaud = nullptr;
    QComboBox *uartBits = nullptr;
    QComboBox *uartParity = nullptr;
    QComboBox *uartStops = nullptr;
    QComboBox *spiPolarity = nullptr;
    QComboBox *spiPhase = nullptr;
    QComboBox *spiOrder = nullptr;
    QSpinBox *spiWordSize = nullptr;
    QLabel protocolHint;
    QWidget protocolHeader;
    QLabel protocolDetails;
    QComboBox protocolFormat;
    QPlainTextEdit protocolConsole;
    QJsonObject protocolCapture;
    QList<Transmission> transmissions;
    Transmission pendingTransmission{};
    qsizetype expectedReadLength = 0;
    QElapsedTimer consoleClock;
    qint64 droppedRecords = 0;
    QWidget transmitControls;
    QWidget masterClockControls;
    QSpinBox i2cClock;
    QSpinBox spiClock;
    QWidget i2cTarget;
    QSpinBox i2cAddress;
    QSpinBox i2cReadLength;
    QLabel payloadLabel;
    QLineEdit transmitData;
    QPushButton send{tr("Send")};
    QLabel status;
    QTimer captureTimer;
    QTimer protocolRenderTimer;
    VisaClient visaClient;
    QThreadPool visaWorker;
    QFutureWatcher<CaptureResult> watcher;
};
}

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    AnalyzerWindow window;
    window.show();
    return app.exec();
}
