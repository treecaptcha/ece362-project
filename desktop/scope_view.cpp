#include "scope_view.h"

#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>

double ScopeView::spanMilliseconds(double sampleRate) {
    return sampleRate > 0 ? (SamplesPerTrace - 1) * 1000.0 / sampleRate : 0;
}

void ScopeView::setCapture(const QJsonObject &block) {
    capture = block;
    update();
}

void ScopeView::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#141d26"));
    const auto samples = capture.value("samples").toArray();
    const double rate = capture.value("sample_hz").toDouble();
    const double reference = capture.value("reference_mv").toDouble() / 1000.0;
    const QRectF plot = QRectF(rect()).adjusted(68, 20, -46, -36);
    const QColor labels("#c4d3df");
    const QColor grid("#30414f");
    if (samples.size() != SamplesPerTrace || rate <= 0 || reference <= 0) {
        painter.setPen(labels);
        painter.drawText(rect(), Qt::AlignCenter, tr("Start to view the ADC signal"));
        return;
    }
    if (plot.width() <= 0 || plot.height() <= 0)
        return;

    const double durationMs = spanMilliseconds(rate);
    for (int division = 0; division <= 4; ++division) {
        const double fraction = division / 4.0;
        const double y = plot.bottom() - plot.height() * fraction;
        painter.setPen(grid);
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter.setPen(labels);
        painter.drawText(QRectF(4, y - 10, plot.left() - 12, 20),
                         Qt::AlignRight | Qt::AlignVCenter,
                         tr("%1 V").arg(reference * fraction, 0, 'f', 2));
    }
    for (int division = 0; division <= 5; ++division) {
        const double fraction = division / 5.0;
        const double x = plot.left() + plot.width() * fraction;
        painter.setPen(grid);
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        painter.setPen(labels);
        painter.drawText(QRectF(x - 43, plot.bottom() + 6, 86, 20),
                         Qt::AlignCenter, tr("%1 ms").arg(durationMs * fraction, 0, 'g', 4));
    }

    QPainterPath trace;
    for (qsizetype index = 0; index < samples.size(); ++index) {
        const double x = plot.left() + plot.width() * index / (SamplesPerTrace - 1);
        const double value = qBound(0, samples.at(index).toInt(), 4095);
        const double y = plot.bottom() - plot.height() * value / 4095.0;
        if (index == 0)
            trace.moveTo(x, y);
        else
            trace.lineTo(x, y);
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#63e1b0"), 1.5));
    painter.drawPath(trace);
}
