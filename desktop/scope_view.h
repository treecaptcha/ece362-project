#pragma once

#include <QJsonObject>
#include <QWidget>

class ScopeView final : public QWidget {
public:
    static constexpr int SamplesPerTrace = 512;
    static double spanMilliseconds(double sampleRate);
    void setCapture(const QJsonObject &block);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QJsonObject capture;
};
