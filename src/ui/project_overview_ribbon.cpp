#include "ui/project_overview_ribbon.hpp"

#include <QColor>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace vmsound::ui {
namespace {

[[nodiscard]] QColor blend(const QColor& from, const QColor& to, float amount) {
    const float t = std::clamp(amount, 0.0F, 1.0F);
    return QColor(
        static_cast<int>(std::lround(
            static_cast<float>(from.red()) +
            (static_cast<float>(to.red()) - static_cast<float>(from.red())) * t)),
        static_cast<int>(std::lround(
            static_cast<float>(from.green()) +
            (static_cast<float>(to.green()) - static_cast<float>(from.green())) * t)),
        static_cast<int>(std::lround(
            static_cast<float>(from.blue()) +
            (static_cast<float>(to.blue()) - static_cast<float>(from.blue())) * t)));
}

[[nodiscard]] QColor envelopeColor(float amplitude) {
    const QColor dark("#243746");
    const QColor blue("#5ba8ff");
    const QColor ember("#ff7a45");
    const QColor amber("#ffb547");
    const QColor hot("#fff1d6");

    const float value = std::clamp(amplitude, 0.0F, 1.0F);
    if (value < 0.42F) return blend(dark, blue, value / 0.42F);
    if (value < 0.72F) return blend(blue, ember, (value - 0.42F) / 0.30F);
    if (value < 0.90F) return blend(ember, amber, (value - 0.72F) / 0.18F);
    return blend(amber, hot, (value - 0.90F) / 0.10F);
}

} // namespace

ProjectOverviewRibbon::ProjectOverviewRibbon(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setMinimumHeight(168);
}

void ProjectOverviewRibbon::setPeaks(std::vector<float> peaks) {
    peaks_ = std::move(peaks);
    update();
}

void ProjectOverviewRibbon::setPlayheadFraction(float fraction) {
    const float clamped = std::clamp(fraction, 0.0F, 1.0F);
    if (std::abs(clamped - playhead_fraction_) < 0.001F) return;
    playhead_fraction_ = clamped;
    update();
}

void ProjectOverviewRibbon::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(rect(), QColor("#0c0c0d"));

    const int view_width = width();
    const int view_height = height();
    if (view_width <= 0 || view_height <= 0) return;

    const int center = view_height / 2;
    painter.setPen(QPen(QColor(255, 255, 255, 42), 1));
    painter.drawLine(0, center, view_width, center);

    if (peaks_.empty()) return;

    const int amplitude_limit = std::max(1, static_cast<int>(
        std::lround(static_cast<double>(view_height) * 0.46)));
    for (int x = 0; x < view_width; ++x) {
        const auto begin = static_cast<std::size_t>(
            (static_cast<std::uint64_t>(x) * peaks_.size()) /
            static_cast<std::uint64_t>(view_width));
        const auto end = std::max(begin + 1U, static_cast<std::size_t>(
            (static_cast<std::uint64_t>(x + 1) * peaks_.size()) /
            static_cast<std::uint64_t>(view_width)));

        float peak = 0.0F;
        for (auto index = begin; index < std::min(end, peaks_.size()); ++index) {
            peak = std::max(peak, peaks_[index]);
        }
        const int half_height = std::clamp(
            static_cast<int>(std::lround(
                static_cast<double>(peak) * amplitude_limit)),
            1, amplitude_limit);

        painter.setPen(QPen(envelopeColor(peak), 1));
        painter.drawLine(x, center - half_height, x, center + half_height);
    }

    const int playhead_x = std::clamp(
        static_cast<int>(std::lround(
            static_cast<double>(playhead_fraction_) * (view_width - 1))),
        0, view_width - 1);
    painter.setPen(QPen(QColor(255, 181, 71, 90), 4));
    painter.drawLine(playhead_x, 0, playhead_x, view_height);
    painter.setPen(QPen(QColor("#fff1d6"), 1));
    painter.drawLine(playhead_x, 0, playhead_x, view_height);
}

} // namespace vmsound::ui
