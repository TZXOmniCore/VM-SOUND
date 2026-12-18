#include "ui/desktop_main_window.hpp"
#include "ui/project_overview_ribbon.hpp"

#include "audio/audio_types.hpp"
#include "audio/stereo_compressor.hpp"
#include "export/wav_project_exporter.hpp"
#include "projects/project_store.hpp"

#include <QCloseEvent>
#include <QCheckBox>
#include <QColor>
#include <QCursor>
#include <QAbstractSpinBox>
#include <QAbstractItemView>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QDial>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPolygon>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QFont>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QPen>
#include <QPixmap>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QStyle>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QStringList>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace vmsound::ui {

constexpr auto kBg0 = "#0c0c0d";
constexpr auto kBg1 = "#121214";
constexpr auto kBg2 = "#1a1a1d";
constexpr auto kBg3 = "#232327";
constexpr auto kBg4 = "#303035";
constexpr auto kLine = "rgba(255,255,255,0.10)";
constexpr auto kLine2 = "rgba(255,255,255,0.20)";
constexpr auto kText = "#ededf0";
constexpr auto kMuted = "#a4a4ad";
constexpr auto kAmber = "#ffb547";
constexpr auto kCool = "#35c9b8";

[[nodiscard]] QString qstr(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

[[nodiscard]] std::string utf8(const QString& value) {
    const auto bytes = value.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

[[nodiscard]] QString fmtTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
    const auto whole = static_cast<std::uint64_t>(seconds);
    const auto hours = whole / 3600U;
    const auto minutes = (whole / 60U) % 60U;
    const auto secs = whole % 60U;
    const auto millis = static_cast<unsigned>(std::fmod(seconds, 1.0) * 1000.0);
    if (hours > 0U) {
        return QString("%1:%2:%3.%4")
            .arg(hours, 2, 10, QLatin1Char('0'))
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'))
            .arg(millis, 3, 10, QLatin1Char('0'));
    }
    return QString("%1:%2.%3")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'))
        .arg(millis, 3, 10, QLatin1Char('0'));
}

[[nodiscard]] QString dbText(float value) {
    if (!std::isfinite(value) || value <= -89.9F) return QStringLiteral("−∞ dB");
    return QString("%1 dB").arg(value, 0, 'f', 1);
}

[[nodiscard]] float linearToDb(float value) {
    if (!std::isfinite(value) || value <= 1.0e-9F) return -90.0F;
    return 20.0F * std::log10(value);
}

[[nodiscard]] QWidget* makeHeading(
    const QString& title, const QString& subtitle = QString()) {
    auto* box = new QWidget;
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(34, 26, 34, 12);
    layout->setSpacing(6);
    auto* h = new QLabel(title);
    h->setObjectName("PageTitle");
    layout->addWidget(h);
    if (!subtitle.isEmpty()) {
        auto* p = new QLabel(subtitle);
        p->setObjectName("PageSubtitle");
        p->setWordWrap(true);
        layout->addWidget(p);
    }
    return box;
}

[[nodiscard]] QFrame* makeCard(const QString& title) {
    auto* card = new QFrame;
    card->setObjectName("PanelCard");
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(18, 16, 18, 18);
    layout->setSpacing(12);
    auto* heading = new QLabel(title);
    heading->setObjectName("SectionTitle");
    layout->addWidget(heading);
    return card;
}

[[nodiscard]] QPushButton* makeButton(
    const QString& text, bool primary = false, QWidget* parent = nullptr) {
    auto* button = new QPushButton(text, parent);
    if (primary) button->setProperty("primary", true);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

[[nodiscard]] QDoubleSpinBox* makeNumber(
    double minimum, double maximum, double value, int decimals = 1,
    const QString& suffix = QString()) {
    auto* spin = new QDoubleSpinBox;
    spin->setRange(minimum, maximum);
    spin->setDecimals(decimals);
    spin->setSingleStep(decimals == 0 ? 1.0 : 0.1);
    spin->setValue(value);
    spin->setSuffix(suffix);
    spin->setKeyboardTracking(false);
    return spin;
}

[[nodiscard]] QProgressBar* makeMeter(QWidget* parent = nullptr) {
    auto* meter = new QProgressBar(parent);
    meter->setRange(0, 1000);
    meter->setValue(0);
    meter->setTextVisible(false);
    meter->setOrientation(Qt::Horizontal);
    meter->setFixedSize(104, 7);
    meter->setObjectName("LevelMeter");
    return meter;
}

class LogoMark final : public QWidget {
public:
    explicit LogoMark(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(24, 24);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QLinearGradient gradient(0.0, height(), 0.0, 0.0);
        gradient.setColorAt(0.0, QColor("#8b7bff"));
        gradient.setColorAt(0.5, QColor("#e255b4"));
        gradient.setColorAt(1.0, QColor("#ffb547"));
        painter.setPen(Qt::NoPen);
        painter.setBrush(gradient);
        const auto scale = static_cast<double>(width()) / 32.0;
        const std::array<QRectF, 5> bars{
            QRectF(3.0 * scale, 8.0 * scale, 3.6 * scale, 16.0 * scale),
            QRectF(8.6 * scale, 14.0 * scale, 3.6 * scale, 10.0 * scale),
            QRectF(14.2 * scale, 4.0 * scale, 3.6 * scale, 24.0 * scale),
            QRectF(19.8 * scale, 12.0 * scale, 3.6 * scale, 12.0 * scale),
            QRectF(25.4 * scale, 7.0 * scale, 3.6 * scale, 18.0 * scale)
        };
        const double radius = 1.8 * scale;
        for (const auto& bar : bars) painter.drawRoundedRect(bar, radius, radius);
    }
};

[[nodiscard]] QPixmap renderNavigationGlyph(
    std::size_t index, const QColor& color) {
    QPixmap image(48, 48);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(2.0, 2.0);
    painter.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    switch (index) {
    case 0U: // Projeto: casa
        painter.drawLine(QPointF(3.5, 10.5), QPointF(12.0, 3.5));
        painter.drawLine(QPointF(12.0, 3.5), QPointF(20.5, 10.5));
        painter.drawRoundedRect(QRectF(5.5, 10.0, 13.0, 10.0), 1.2, 1.2);
        painter.drawLine(QPointF(10.0, 20.0), QPointF(10.0, 14.5));
        painter.drawLine(QPointF(14.0, 20.0), QPointF(14.0, 14.5));
        break;
    case 1U: // Editor: trilhas e cursor
        painter.drawLine(3.5, 6.5, 20.5, 6.5);
        painter.drawLine(3.5, 12.0, 20.5, 12.0);
        painter.drawLine(3.5, 17.5, 20.5, 17.5);
        painter.drawRoundedRect(QRectF(6.0, 4.0, 3.0, 5.0), 1.0, 1.0);
        painter.drawRoundedRect(QRectF(13.0, 9.5, 3.0, 5.0), 1.0, 1.0);
        painter.drawLine(18.5, 3.5, 18.5, 20.5);
        break;
    case 2U: // Mixer: três faders
        painter.drawLine(5.0, 3.5, 5.0, 20.5);
        painter.drawLine(12.0, 3.5, 12.0, 20.5);
        painter.drawLine(19.0, 3.5, 19.0, 20.5);
        painter.drawRoundedRect(QRectF(3.0, 7.0, 4.0, 3.5), 1.4, 1.4);
        painter.drawRoundedRect(QRectF(10.0, 14.0, 4.0, 3.5), 1.4, 1.4);
        painter.drawRoundedRect(QRectF(17.0, 5.0, 4.0, 3.5), 1.4, 1.4);
        break;
    case 3U: // Mídia: pasta
        painter.drawLine(3.5, 7.0, 9.5, 7.0);
        painter.drawLine(9.5, 7.0, 11.5, 9.5);
        painter.drawLine(11.5, 9.5, 20.5, 9.5);
        painter.drawRoundedRect(QRectF(3.5, 8.0, 17.0, 11.5), 1.5, 1.5);
        break;
    case 4U: // Efeitos: controles deslizantes
        painter.drawLine(3.5, 6.0, 20.5, 6.0);
        painter.drawLine(3.5, 12.0, 20.5, 12.0);
        painter.drawLine(3.5, 18.0, 20.5, 18.0);
        painter.drawEllipse(QPointF(8.0, 6.0), 2.0, 2.0);
        painter.drawEllipse(QPointF(15.0, 12.0), 2.0, 2.0);
        painter.drawEllipse(QPointF(10.0, 18.0), 2.0, 2.0);
        break;
    case 5U: // Exportar: seta para fora
        painter.drawLine(12.0, 14.5, 12.0, 3.5);
        painter.drawLine(7.5, 8.0, 12.0, 3.5);
        painter.drawLine(12.0, 3.5, 16.5, 8.0);
        painter.drawLine(4.0, 14.0, 4.0, 20.5);
        painter.drawLine(4.0, 20.5, 20.0, 20.5);
        painter.drawLine(20.0, 20.5, 20.0, 14.0);
        break;
    default: // Motor: engrenagem simplificada
        painter.drawEllipse(QPointF(12.0, 12.0), 4.3, 4.3);
        painter.drawEllipse(QPointF(12.0, 12.0), 1.5, 1.5);
        for (int spoke = 0; spoke < 8; ++spoke) {
            const double angle = static_cast<double>(spoke) * 0.7853981633974483;
            const QPointF inner(12.0 + std::cos(angle) * 5.2,
                                12.0 + std::sin(angle) * 5.2);
            const QPointF outer(12.0 + std::cos(angle) * 8.0,
                                12.0 + std::sin(angle) * 8.0);
            painter.drawLine(inner, outer);
        }
        break;
    }
    return image;
}

[[nodiscard]] QIcon makeNavigationIcon(std::size_t index) {
    QIcon icon;
    icon.addPixmap(
        renderNavigationGlyph(index, QColor("#a4a4ad")),
        QIcon::Normal, QIcon::Off);
    icon.addPixmap(
        renderNavigationGlyph(index, QColor("#ffb547")),
        QIcon::Selected, QIcon::On);
    return icon;
}

class AudioImportDropZone final : public QFrame {
public:
    explicit AudioImportDropZone(QWidget* parent = nullptr)
        : QFrame(parent) {
        setAcceptDrops(true);
        setProperty("dragActive", false);
    }

    std::function<void(const std::vector<std::filesystem::path>&)> onFilesDropped;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() == nullptr || !event->mimeData()->hasUrls()) {
            event->ignore();
            return;
        }
        setDragActive(true);
        event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData() != nullptr && event->mimeData()->hasUrls()) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        setDragActive(false);
        event->accept();
    }

    void dropEvent(QDropEvent* event) override {
        setDragActive(false);
        if (event->mimeData() == nullptr || !event->mimeData()->hasUrls()) {
            event->ignore();
            return;
        }

        std::vector<std::filesystem::path> files;
        const auto urls = event->mimeData()->urls();
        files.reserve(static_cast<std::size_t>(urls.size()));
        for (const auto& url : urls) {
            if (!url.isLocalFile()) continue;
            const auto local_path = url.toLocalFile();
            if (local_path.isEmpty()) continue;
            files.emplace_back(local_path.toStdWString());
        }

        if (files.empty()) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        if (onFilesDropped) onFilesDropped(files);
    }

private:
    void setDragActive(bool active) {
        setProperty("dragActive", active);
        if (style() != nullptr) {
            style()->unpolish(this);
            style()->polish(this);
        }
        update();
    }
};

class MediaWaveGlyph final : public QWidget {
public:
    explicit MediaWaveGlyph(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(34, 34);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(QColor("#ffb547"), 2.2, Qt::SolidLine,
            Qt::RoundCap, Qt::RoundJoin));
        constexpr std::array<int, 9> heights{8, 15, 23, 12, 27, 17, 10, 20, 8};
        const int center = height() / 2;
        const int left = 4;
        const int step = 3;
        for (std::size_t i = 0; i < heights.size(); ++i) {
            const int x = left + static_cast<int>(i) * step;
            const int half = heights[i] / 2;
            painter.drawLine(x, center - half, x, center + half);
        }
    }
};

class EqResponseCanvas final : public QWidget {
public:
    explicit EqResponseCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(190);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setData(
        std::array<projects::ProjectEqualizerBandSettings,
            projects::kProjectEqualizerBandCount> bands,
        std::uint32_t sample_rate) {
        bands_ = std::move(bands);
        sample_rate_ = std::max(1U, sample_rate);
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), QColor("#121214"));

        const QRectF plot(38.0, 12.0, std::max(1, width() - 52),
            std::max(1, height() - 38));
        const auto x = [&plot](double frequency) {
            const double bounded = std::clamp(frequency, 20.0, 20000.0);
            return plot.left() +
                (std::log10(bounded) - std::log10(20.0)) / 3.0 * plot.width();
        };
        const auto y = [&plot](double decibels) {
            return plot.top() +
                (24.0 - std::clamp(decibels, -24.0, 24.0)) / 48.0 * plot.height();
        };

        painter.setFont(QFont(QStringLiteral("Segoe UI"), 8));
        painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        for (const double db : {-24.0, -12.0, 0.0, 12.0, 24.0}) {
            painter.drawLine(QPointF(plot.left(), y(db)),
                QPointF(plot.right(), y(db)));
            painter.setPen(QColor("#8a8a93"));
            painter.drawText(QRectF(0, y(db) - 8, 31, 16),
                Qt::AlignRight | Qt::AlignVCenter,
                db > 0.0 ? QString("+%1").arg(db, 0, 'f', 0)
                    : QString::number(db, 'f', 0));
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        }

        constexpr std::array<double, 10> frequencies{
            20.0, 50.0, 100.0, 200.0, 500.0,
            1000.0, 2000.0, 5000.0, 10000.0, 20000.0};
        for (const double frequency : frequencies) {
            const double px = x(frequency);
            painter.drawLine(QPointF(px, plot.top()),
                QPointF(px, plot.bottom()));
            const QString label = frequency >= 1000.0
                ? QString("%1k").arg(frequency / 1000.0, 0, 'f',
                    frequency >= 10000.0 ? 0 : 0)
                : QString::number(static_cast<int>(frequency));
            painter.setPen(QColor("#8a8a93"));
            painter.drawText(QRectF(px - 18, plot.bottom() + 4, 36, 14),
                Qt::AlignHCenter | Qt::AlignVCenter, label);
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        }

        painter.setPen(QPen(QColor(255, 255, 255, 80), 1));
        painter.drawLine(QPointF(plot.left(), y(0.0)),
            QPointF(plot.right(), y(0.0)));

        const auto response_at = [this](double frequency) {
            constexpr double pi = 3.14159265358979323846;
            const double sample_rate = static_cast<double>(sample_rate_);
            double total = 0.0;
            for (const auto& band : bands_) {
                if (!band.enabled || std::abs(band.gain_db) < 1.0e-6F) continue;
                const double center = std::clamp(
                    static_cast<double>(band.frequency_hz), 20.0,
                    sample_rate * 0.45);
                const double q = std::max(0.1, static_cast<double>(band.q));
                const double amplitude = std::pow(
                    10.0, static_cast<double>(band.gain_db) / 40.0);
                const double w0 = 2.0 * pi * center / sample_rate;
                const double alpha = std::sin(w0) / (2.0 * q);
                const double cosine = std::cos(w0);
                const double b0 = 1.0 + alpha * amplitude;
                const double b1 = -2.0 * cosine;
                const double b2 = 1.0 - alpha * amplitude;
                const double a0 = 1.0 + alpha / amplitude;
                const double a1 = -2.0 * cosine;
                const double a2 = 1.0 - alpha / amplitude;
                const double w = 2.0 * pi * frequency / sample_rate;
                const double cw = std::cos(w), c2w = std::cos(2.0 * w);
                const double sw = std::sin(w), s2w = std::sin(2.0 * w);
                const double nr = b0 + b1 * cw + b2 * c2w;
                const double ni = -b1 * sw - b2 * s2w;
                const double dr = a0 + a1 * cw + a2 * c2w;
                const double di = -a1 * sw - a2 * s2w;
                const double numerator = nr * nr + ni * ni;
                const double denominator = dr * dr + di * di;
                if (denominator > 1.0e-18 && numerator > 1.0e-18) {
                    total += 10.0 * std::log10(numerator / denominator);
                }
            }
            return std::clamp(total, -24.0, 24.0);
        };

        constexpr int points = 240;
        QPainterPath curve;
        for (int index = 0; index <= points; ++index) {
            const double fraction = static_cast<double>(index) / points;
            const double frequency = 20.0 * std::pow(1000.0, fraction);
            const QPointF point(x(frequency), y(response_at(frequency)));
            if (index == 0) curve.moveTo(point);
            else curve.lineTo(point);
        }

        QPainterPath area = curve;
        area.lineTo(plot.right(), y(0.0));
        area.lineTo(plot.left(), y(0.0));
        area.closeSubpath();
        painter.fillPath(area, QColor(255, 181, 71, 24));
        painter.setPen(QPen(QColor("#ffb547"), 2.0));
        painter.drawPath(curve);

        const std::array<QColor, projects::kProjectEqualizerBandCount> colors{
            QColor("#5ba8ff"), QColor("#35c9b8"), QColor("#a8db5a"),
            QColor("#e8c26a"), QColor("#e07a5f"), QColor("#ff8fb1"),
            QColor("#c58bff"), QColor("#7ad7f0")};
        for (std::size_t index = 0; index < bands_.size(); ++index) {
            const auto& band = bands_[index];
            if (!band.enabled) continue;
            const QPointF center(x(band.frequency_hz), y(band.gain_db));
            painter.setBrush(colors[index]);
            painter.setPen(QPen(QColor("#0c0c0d"), 2));
            painter.drawEllipse(center, 4.5, 4.5);
        }
    }

private:
    std::array<projects::ProjectEqualizerBandSettings,
        projects::kProjectEqualizerBandCount> bands_{};
    std::uint32_t sample_rate_{48000U};
};

class CompressorCurveCanvas final : public QWidget {
public:
    explicit CompressorCurveCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(190);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setSettings(projects::ProjectCompressorSettings settings) {
        settings_ = settings;
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), QColor("#121214"));

        const QRectF plot(36.0, 12.0, std::max(1, width() - 48),
            std::max(1, height() - 38));
        const auto x = [&plot](double db) {
            return plot.left() + (db + 60.0) / 60.0 * plot.width();
        };
        const auto y = [&plot](double db) {
            return plot.top() +
                (12.0 - std::clamp(db, -60.0, 12.0)) / 72.0 * plot.height();
        };

        painter.setFont(QFont(QStringLiteral("Segoe UI"), 8));
        painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        for (const double db : {-60.0, -40.0, -20.0, 0.0}) {
            painter.drawLine(QPointF(x(db), plot.top()),
                QPointF(x(db), plot.bottom()));
            painter.setPen(QColor("#8a8a93"));
            painter.drawText(QRectF(x(db) - 18, plot.bottom() + 4, 36, 14),
                Qt::AlignHCenter | Qt::AlignVCenter,
                db == 0.0 ? QStringLiteral("0") : QString::number(db, 'f', 0));
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        }
        for (const double db : {-60.0, -40.0, -20.0, 0.0, 12.0}) {
            painter.drawLine(QPointF(plot.left(), y(db)),
                QPointF(plot.right(), y(db)));
            painter.setPen(QColor("#8a8a93"));
            painter.drawText(QRectF(0, y(db) - 8, 30, 16),
                Qt::AlignRight | Qt::AlignVCenter,
                db > 0.0 ? QString("+%1").arg(db, 0, 'f', 0)
                    : QString::number(db, 'f', 0));
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1));
        }

        QPen unity_pen(QColor(255, 255, 255, 70), 1, Qt::DashLine);
        painter.setPen(unity_pen);
        painter.drawLine(QPointF(x(-60.0), y(-60.0)),
            QPointF(x(0.0), y(0.0)));

        const auto& c = settings_;
        const double threshold = c.threshold_db;
        const double ratio = std::max(1.0, static_cast<double>(c.ratio));
        const double knee = std::max(0.0, static_cast<double>(c.knee_db));
        const auto output = [&](double input) {
            double result = input;
            if (2.0 * (input - threshold) < -knee) {
                result = input;
            } else if (knee > 0.0 &&
                2.0 * std::abs(input - threshold) <= knee) {
                result = input + (1.0 / ratio - 1.0) *
                    std::pow(input - threshold + knee / 2.0, 2.0) /
                    (2.0 * knee);
            } else {
                result = threshold + (input - threshold) / ratio;
            }
            return result + static_cast<double>(c.makeup_gain_db);
        };

        QPainterPath curve;
        for (int index = 0; index <= 180; ++index) {
            const double input = -60.0 + 60.0 *
                static_cast<double>(index) / 180.0;
            const QPointF point(x(input), y(output(input)));
            if (index == 0) curve.moveTo(point);
            else curve.lineTo(point);
        }
        painter.setPen(QPen(c.enabled ? QColor("#ffb547") : QColor("#6c6c75"),
            2.0));
        painter.drawPath(curve);

        QPen threshold_pen(QColor(255, 181, 71, 120), 1, Qt::DashLine);
        painter.setPen(threshold_pen);
        painter.drawLine(QPointF(x(threshold), plot.top()),
            QPointF(x(threshold), plot.bottom()));
    }

private:
    projects::ProjectCompressorSettings settings_{};
};

class TrackLevelMeter final : public QWidget {
public:
    explicit TrackLevelMeter(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedWidth(8);
        setMinimumHeight(112);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
    }

    void setLevel(float level) {
        const float normalized = std::isfinite(level)
            ? std::clamp(level, 0.0F, 1.0F)
            : 0.0F;
        if (std::abs(normalized - level_) < 0.002F) return;
        level_ = normalized;
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.fillRect(rect(), QColor("#070708"));

        const int filled_height = static_cast<int>(
            std::lround(static_cast<double>(height()) * level_));
        if (filled_height <= 0) return;

        QLinearGradient gradient(0.0, height(), 0.0, 0.0);
        gradient.setColorAt(0.0, QColor("#35c9b8"));
        gradient.setColorAt(0.52, QColor("#35c9b8"));
        gradient.setColorAt(0.76, QColor("#ffb547"));
        gradient.setColorAt(0.90, QColor("#ff7a45"));
        gradient.setColorAt(1.0, QColor("#ff4d5e"));
        painter.fillRect(QRect(0, height() - filled_height, width(), filled_height), gradient);

        painter.setPen(QPen(QColor(7, 6, 13, 190), 1));
        for (int y = height() - 4; y > 0; y -= 4) {
            painter.drawLine(0, y, width(), y);
        }
    }

private:
    float level_{0.0F};
};

class TimelineCanvas final : public QWidget {
public:
    explicit TimelineCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumSize(950, 210);
        setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
    }

    [[nodiscard]] bool isDraggingRegion() const noexcept { return drag_active_; }

    void zoom(double factor) {
        pixels_per_second_ = std::clamp(pixels_per_second_ * factor, 8.0, 900.0);
        if (waveforms_ != nullptr) {
            setProject(project_, selected_track_, selected_region_, playhead_frame_, *waveforms_);
        }
    }

    void fitZoom() {
        pixels_per_second_ = 72.0;
        if (waveforms_ != nullptr) {
            setProject(project_, selected_track_, selected_region_, playhead_frame_, *waveforms_);
        }
    }

    void setProject(
        projects::ProjectDocument project,
        std::string selected_track,
        std::string selected_region,
        std::uint64_t playhead,
        const std::unordered_map<std::string, audio::WaveformPyramid>& waveforms) {
        project_ = std::move(project);
        selected_track_ = std::move(selected_track);
        selected_region_ = std::move(selected_region);
        playhead_frame_ = playhead;
        waveforms_ = &waveforms;
        double duration = 8.0;
        for (const auto& track : project_.tracks) {
            for (const auto& region : track.regions) {
                duration = std::max(duration,
                    static_cast<double>(region.timeline_start_frame + region.length_frames) /
                    static_cast<double>(project_.settings.sample_rate));
            }
        }
        const auto width = static_cast<int>(std::min(
            1'000'000.0, std::max(950.0, 236.0 + duration * pixels_per_second_ + 90.0)));
        const auto height = std::max(210, 30 + static_cast<int>(project_.tracks.size()) * 100 + 12);
        setMinimumSize(width, height);
        update();
    }

    std::function<void(const std::string&)> onTrackSelected;
    std::function<void(const std::string&, const std::string&)> onRegionSelected;
    std::function<bool(
        const std::string&,
        const projects::ClipRegionDefinition&,
        const projects::ClipRegionDefinition&)> onRegionChanged;
    std::function<void(const std::string&, bool)> onMuteChanged;
    std::function<void(const std::string&, bool)> onSoloChanged;
    std::function<void(double)> onSeek;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), QColor(kBg0));

        constexpr int header_width = 236;
        constexpr int ruler_height = 30;
        constexpr int lane_height = 100;

        painter.fillRect(QRect(0, 0, width(), ruler_height), QColor(kBg1));
        painter.setPen(QColor(kLine2));
        painter.drawLine(0, ruler_height - 1, width(), ruler_height - 1);
        painter.fillRect(QRect(0, ruler_height, header_width, height()), QColor(kBg1));
        painter.drawLine(header_width, 0, header_width, height());

        const auto sample_rate = std::max<std::uint32_t>(8000U, project_.settings.sample_rate);
        double duration = 8.0;
        for (const auto& track : project_.tracks) {
            for (const auto& region : track.regions) {
                duration = std::max(duration,
                    static_cast<double>(region.timeline_start_frame + region.length_frames) /
                    static_cast<double>(sample_rate));
            }
        }
        const int major_step = duration > 240.0 ? 30 : duration > 90.0 ? 15 : 5;
        painter.setFont(QFont("Segoe UI", 9));
        for (int second = 0; second <= static_cast<int>(duration) + major_step;
             second += major_step) {
            const int x = header_width + static_cast<int>(second * pixels_per_second_);
            painter.setPen(QColor("#55555c"));
            painter.drawLine(x, ruler_height - 9, x, height());
            painter.setPen(QColor(kMuted));
            painter.drawText(x + 5, 18, QString::number(second) + " s");
        }

        static const std::array<QColor, 8> track_colors{
            QColor("#5ba8ff"), QColor("#35c9b8"), QColor("#b08cff"),
            QColor("#ffb547"), QColor("#e276bd"), QColor("#79c4ef"),
            QColor("#d08a63"), QColor("#a5c66a")
        };

        for (std::size_t index = 0; index < project_.tracks.size(); ++index) {
            const auto& track = project_.tracks[index];
            const int y = ruler_height + static_cast<int>(index) * lane_height;
            const QColor color = track_colors[index % track_colors.size()];
            painter.fillRect(QRect(0, y, width(), lane_height),
                track.id == selected_track_ ? QColor("#111113") : QColor(kBg0));
            painter.setPen(QColor(kLine));
            painter.drawLine(0, y + lane_height - 1, width(), y + lane_height - 1);
            painter.fillRect(QRect(0, y, 4, lane_height), color);
            painter.setPen(QColor(kText));
            painter.setFont(QFont("Segoe UI", 10, QFont::DemiBold));
            painter.drawText(QRect(16, y + 13, 186, 22), Qt::AlignVCenter,
                qstr(track.name));
            painter.setFont(QFont("Segoe UI", 9));
            painter.setPen(QColor(kMuted));
            painter.drawText(16, y + 38,
                QString("%1 dB").arg(track.gain_db, 0, 'f', 1));

            const QRect mute_rect(154, y + 64, 28, 23);
            const QRect solo_rect(188, y + 64, 28, 23);
            painter.setPen(QColor(kLine2));
            painter.setBrush(track.muted ? QColor("#49330d") : QColor(kBg0));
            painter.drawRoundedRect(mute_rect, 3, 3);
            painter.setBrush(track.solo ? QColor(kCool) : QColor(kBg0));
            painter.drawRoundedRect(solo_rect, 3, 3);
            painter.setPen(track.muted ? QColor(kAmber) : QColor(kMuted));
            painter.drawText(mute_rect, Qt::AlignCenter, "M");
            painter.setPen(track.solo ? QColor("#05251f") : QColor(kMuted));
            painter.drawText(solo_rect, Qt::AlignCenter, "S");

            for (const auto& region : track.regions) {
                const double start_seconds =
                    static_cast<double>(region.timeline_start_frame) / sample_rate;
                const double length_seconds =
                    static_cast<double>(region.length_frames) / sample_rate;
                const int x = header_width + static_cast<int>(start_seconds * pixels_per_second_);
                const int w = std::max(12, static_cast<int>(length_seconds * pixels_per_second_));
                const QRect clip(x, y + 8, w, lane_height - 16);
                const bool selected_region = region.id == selected_region_;
                painter.setPen(QPen(
                    selected_region ? QColor(kAmber) : color.lighter(135),
                    selected_region ? 2 : 1));
                painter.setBrush(QColor(color.red(), color.green(), color.blue(),
                    selected_region ? 58 : 38));
                painter.drawRoundedRect(clip, 4, 4);
                if (selected_region) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(kAmber));
                    painter.drawRoundedRect(QRect(clip.left() + 3, clip.top() + 4, 4, 16), 2, 2);
                    painter.drawRoundedRect(QRect(clip.right() - 7, clip.top() + 4, 4, 16), 2, 2);
                }
                painter.setPen(color.lighter(135));
                painter.setFont(QFont("Segoe UI", 9, QFont::DemiBold));
                QString media_name = qstr(region.asset_id);
                const auto asset = std::find_if(project_.assets.begin(), project_.assets.end(),
                    [&region](const auto& item) { return item.id == region.asset_id; });
                if (asset != project_.assets.end()) {
                    media_name = QString::fromStdString(
                        std::filesystem::path(asset->relative_path).filename().string());
                }
                painter.drawText(clip.adjusted(8, 3, -8, -3),
                    Qt::AlignLeft | Qt::AlignTop, media_name);
                const auto waveform = waveforms_ != nullptr
                    ? waveforms_->find(region.asset_id)
                    : std::unordered_map<std::string, audio::WaveformPyramid>::const_iterator{};
                if (waveforms_ != nullptr && waveform != waveforms_->end() &&
                    !waveform->second.levels.empty() &&
                    waveform->second.channel_count > 0U) {
                    const auto& pyramid = waveform->second;
                    const double frames_per_pixel =
                        static_cast<double>(pyramid.sample_rate) / pixels_per_second_;
                    std::size_t level_index = 0U;
                    for (std::size_t level = 0U; level < pyramid.levels.size(); ++level) {
                        if (static_cast<double>(pyramid.levels[level].frames_per_peak) <=
                            frames_per_pixel) {
                            level_index = level;
                        } else {
                            break;
                        }
                    }
                    const auto& level = pyramid.levels[level_index];
                    const auto channel_count = std::min<std::uint32_t>(
                        2U, std::min(pyramid.channel_count, level.channel_count));
                    if (channel_count > 0U && level.peak_count > 0U) {
                        const double project_rate = static_cast<double>(sample_rate);
                        const double source_rate = static_cast<double>(pyramid.sample_rate);
                        const double source_length =
                            static_cast<double>(region.length_frames) * source_rate / project_rate;
                        const double channel_height =
                            static_cast<double>(clip.height() - 16) / channel_count;
                        painter.setPen(QPen(color.lighter(145), 1.0));
                        for (int column = 0; column < clip.width() - 12; ++column) {
                            const double progress =
                                (static_cast<double>(column) + 0.5) /
                                static_cast<double>(std::max(1, clip.width() - 12));
                            const double source_frame =
                                static_cast<double>(region.source_start_frame) +
                                progress * source_length;
                            const auto peak_index = static_cast<std::uint64_t>(
                                std::max(0.0, std::floor(
                                    source_frame /
                                    static_cast<double>(std::max<std::uint64_t>(
                                        1U, level.frames_per_peak)))));
                            if (peak_index >= level.peak_count) continue;
                            for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
                                const auto peak_offset =
                                    static_cast<std::size_t>(peak_index) * level.channel_count + channel;
                                if (peak_offset >= level.peaks.size()) continue;
                                const auto& peak = level.peaks[peak_offset];
                                const double center_y =
                                    static_cast<double>(clip.top() + 8) +
                                    channel_height * (static_cast<double>(channel) + 0.5);
                                const double amplitude = std::max(1.0, channel_height * 0.46);
                                const double top_y = center_y -
                                    std::clamp(static_cast<double>(peak.maximum), -1.0, 1.0) * amplitude;
                                const double bottom_y = center_y -
                                    std::clamp(static_cast<double>(peak.minimum), -1.0, 1.0) * amplitude;
                                const int waveform_x = clip.left() + 6 + column;
                                painter.drawLine(
                                    waveform_x,
                                    static_cast<int>(std::round(std::min(top_y, bottom_y))),
                                    waveform_x,
                                    static_cast<int>(std::round(std::max(top_y, bottom_y))));
                            }
                        }
                    }
                } else {
                    painter.setPen(QColor(255, 255, 255, 70));
                    painter.drawLine(clip.left() + 7, clip.center().y(),
                        clip.right() - 7, clip.center().y());
                }
            }
        }

        const double cursor_seconds = static_cast<double>(playhead_frame_) / sample_rate;
        const int cursor_x = header_width +
            static_cast<int>(cursor_seconds * pixels_per_second_);
        painter.setPen(QPen(QColor("#fff1d6"), 2));
        painter.drawLine(cursor_x, 0, cursor_x, height());
        painter.setBrush(QColor("#fff1d6"));
        painter.setPen(Qt::NoPen);
        painter.drawPolygon(QPolygon{
            QPoint(cursor_x - 6, 22), QPoint(cursor_x + 6, 22), QPoint(cursor_x, 30)
        });
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        constexpr int header_width = 236;
        constexpr int ruler_height = 30;
        constexpr int lane_height = 100;
        const int y = event->position().toPoint().y();
        const int x = event->position().toPoint().x();
        if (y < ruler_height && x >= header_width) {
            if (onSeek) onSeek(static_cast<double>(x - header_width) / pixels_per_second_);
            event->accept();
            return;
        }
        if (y < ruler_height) return;
        const int index = (y - ruler_height) / lane_height;
        if (index < 0 || static_cast<std::size_t>(index) >= project_.tracks.size()) return;
        const auto& track = project_.tracks[static_cast<std::size_t>(index)];
        const std::string track_id = track.id;
        if (x < header_width) {
            if (x >= 154 && x < 184 && onMuteChanged) {
                onMuteChanged(track_id, !track.muted);
                return;
            }
            if (x >= 188 && x < 220 && onSoloChanged) {
                onSoloChanged(track_id, !track.solo);
                return;
            }
            if (onTrackSelected) onTrackSelected(track_id);
            return;
        }

        const auto sample_rate = std::max<std::uint32_t>(1U, project_.settings.sample_rate);
        const auto clicked_frame = static_cast<std::uint64_t>(std::max(
            0.0, std::floor(static_cast<double>(x - header_width) /
                pixels_per_second_ * static_cast<double>(sample_rate))));
        projects::ClipRegionDefinition hit_region{};
        bool has_hit_region = false;
        int hit_left = 0;
        int hit_right = 0;
        for (const auto& region : track.regions) {
            const auto end_frame = region.timeline_start_frame + region.length_frames;
            if (clicked_frame < region.timeline_start_frame || clicked_frame >= end_frame) continue;
            hit_region = region;
            has_hit_region = true;
            hit_left = header_width + static_cast<int>(
                static_cast<double>(region.timeline_start_frame) /
                static_cast<double>(sample_rate) * pixels_per_second_);
            hit_right = header_width + static_cast<int>(
                static_cast<double>(end_frame) /
                static_cast<double>(sample_rate) * pixels_per_second_);
            break;
        }

        if (has_hit_region) {
            if (onRegionSelected) onRegionSelected(track_id, hit_region.id);
            drag_original_ = hit_region;
            drag_track_id_ = track_id;
            drag_region_id_ = hit_region.id;
            drag_origin_x_ = x;
            if (std::abs(x - hit_left) <= 8) drag_mode_ = DragMode::TrimLeft;
            else if (std::abs(hit_right - x) <= 8) drag_mode_ = DragMode::TrimRight;
            else drag_mode_ = DragMode::Move;
            drag_active_ = true;
            drag_changed_ = false;
            setCursor(drag_mode_ == DragMode::Move
                ? Qt::ClosedHandCursor : Qt::SizeHorCursor);
            event->accept();
            return;
        }

        if (onTrackSelected) onTrackSelected(track_id);
        if (onSeek) {
            onSeek(static_cast<double>(x - header_width) / pixels_per_second_);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!drag_active_ || !(event->buttons() & Qt::LeftButton)) return;
        const auto sample_rate = std::max<std::uint32_t>(1U, project_.settings.sample_rate);
        const auto delta_frames = static_cast<std::int64_t>(std::llround(
            static_cast<double>(event->position().x() - drag_origin_x_) /
            pixels_per_second_ * static_cast<double>(sample_rate)));
        const auto track = std::find_if(project_.tracks.begin(), project_.tracks.end(),
            [this](const auto& item) { return item.id == drag_track_id_; });
        if (track == project_.tracks.end()) return;
        auto region = std::find_if(track->regions.begin(), track->regions.end(),
            [this](const auto& item) { return item.id == drag_region_id_; });
        if (region == track->regions.end()) return;

        projects::ClipRegionDefinition preview = drag_original_;
        const auto minimum_length = std::max<std::uint64_t>(
            1U, static_cast<std::uint64_t>(std::ceil(
                0.005 * static_cast<double>(sample_rate))));
        const auto asset = std::find_if(project_.assets.begin(), project_.assets.end(),
            [this](const auto& item) { return item.id == drag_original_.asset_id; });
        const double source_rate = asset != project_.assets.end() && asset->source_sample_rate > 0U
            ? static_cast<double>(asset->source_sample_rate)
            : static_cast<double>(sample_rate);
        const double source_per_timeline_frame =
            source_rate / static_cast<double>(sample_rate);

        if (drag_mode_ == DragMode::Move) {
            const auto maximum_start = projects::kMaximumProjectTimelineFrame >
                    drag_original_.length_frames
                ? projects::kMaximumProjectTimelineFrame - drag_original_.length_frames
                : 0U;
            const auto proposed = static_cast<long double>(drag_original_.timeline_start_frame) +
                static_cast<long double>(delta_frames);
            preview.timeline_start_frame = static_cast<std::uint64_t>(std::clamp(
                proposed, 0.0L, static_cast<long double>(maximum_start)));
        } else if (drag_mode_ == DragMode::TrimLeft) {
            const auto lower_by_timeline =
                -static_cast<std::int64_t>(std::min<std::uint64_t>(
                    drag_original_.timeline_start_frame,
                    static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())));
            const auto source_limit = static_cast<std::int64_t>(std::min<double>(
                static_cast<double>(std::numeric_limits<std::int64_t>::max()),
                std::floor(static_cast<double>(drag_original_.source_start_frame) /
                    std::max(source_per_timeline_frame, 1.0e-12))));
            const auto lower = std::max(lower_by_timeline, -source_limit);
            const auto upper = static_cast<std::int64_t>(std::min<std::uint64_t>(
                drag_original_.length_frames > minimum_length
                    ? drag_original_.length_frames - minimum_length : 0U,
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())));
            const auto delta = std::clamp(delta_frames, lower, upper);
            const auto source_delta = static_cast<std::int64_t>(std::llround(
                static_cast<double>(delta) * source_per_timeline_frame));
            preview.timeline_start_frame = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(drag_original_.timeline_start_frame) + delta);
            preview.source_start_frame = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(drag_original_.source_start_frame) + source_delta);
            preview.length_frames = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(drag_original_.length_frames) - delta);
        } else if (drag_mode_ == DragMode::TrimRight) {
            std::uint64_t maximum_length =
                projects::kMaximumProjectTimelineFrame - drag_original_.timeline_start_frame;
            if (asset != project_.assets.end() && asset->source_sample_rate > 0U) {
                const auto asset_frames = static_cast<std::uint64_t>(std::max(
                    0.0, std::floor(asset->duration_seconds *
                        static_cast<double>(asset->source_sample_rate))));
                const auto source_remaining = asset_frames > drag_original_.source_start_frame
                    ? asset_frames - drag_original_.source_start_frame : 0U;
                const auto timeline_remaining = static_cast<std::uint64_t>(std::max(
                    0.0, std::floor(static_cast<double>(source_remaining) /
                        std::max(source_per_timeline_frame, 1.0e-12))));
                maximum_length = std::min(maximum_length, timeline_remaining);
            }
            if (maximum_length < minimum_length) return;
            const auto current_plus_delta = static_cast<long double>(drag_original_.length_frames) +
                static_cast<long double>(delta_frames);
            preview.length_frames = static_cast<std::uint64_t>(std::clamp(
                current_plus_delta,
                static_cast<long double>(minimum_length),
                static_cast<long double>(maximum_length)));
        }

        preview.fade_in_frames = std::min(drag_original_.fade_in_frames, preview.length_frames);
        preview.fade_out_frames = std::min(
            drag_original_.fade_out_frames,
            preview.length_frames - preview.fade_in_frames);

        drag_changed_ =
            preview.timeline_start_frame != drag_original_.timeline_start_frame ||
            preview.source_start_frame != drag_original_.source_start_frame ||
            preview.length_frames != drag_original_.length_frames;
        *region = preview;
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!drag_active_ || event->button() != Qt::LeftButton) return;
        drag_active_ = false;
        setCursor(Qt::ArrowCursor);
        if (!drag_changed_) {
            update();
            return;
        }

        const auto track = std::find_if(project_.tracks.begin(), project_.tracks.end(),
            [this](const auto& item) { return item.id == drag_track_id_; });
        if (track == project_.tracks.end()) return;
        const auto region = std::find_if(track->regions.begin(), track->regions.end(),
            [this](const auto& item) { return item.id == drag_region_id_; });
        if (region == track->regions.end()) return;

        const auto edited = *region;
        const bool accepted = onRegionChanged &&
            onRegionChanged(drag_track_id_, drag_original_, edited);
        if (!accepted) {
            const auto current_track = std::find_if(
                project_.tracks.begin(), project_.tracks.end(),
                [this](const auto& item) { return item.id == drag_track_id_; });
            if (current_track != project_.tracks.end()) {
                const auto current_region = std::find_if(
                    current_track->regions.begin(), current_track->regions.end(),
                    [this](const auto& item) { return item.id == drag_region_id_; });
                if (current_region != current_track->regions.end()) {
                    *current_region = drag_original_;
                }
            }
            update();
        }
    }

private:
    enum class DragMode { None, Move, TrimLeft, TrimRight };

    projects::ProjectDocument project_;
    std::string selected_track_;
    std::string selected_region_;
    std::uint64_t playhead_frame_{0U};
    double pixels_per_second_{72.0};
    const std::unordered_map<std::string, audio::WaveformPyramid>* waveforms_{nullptr};
    DragMode drag_mode_{DragMode::None};
    bool drag_active_{false};
    bool drag_changed_{false};
    int drag_origin_x_{0};
    std::string drag_track_id_;
    std::string drag_region_id_;
    projects::ClipRegionDefinition drag_original_;
};

DesktopMainWindow::DesktopMainWindow(
    std::unique_ptr<app::AudioApplication> application,
    std::filesystem::path project_path,
    bool capture_available,
    QWidget* parent)
    : QMainWindow(parent),
      application_(std::move(application)),
      project_path_(std::move(project_path)),
      capture_available_(capture_available) {
    setWindowTitle(QStringLiteral("VM SOUND — 0.1.5"));
    setMinimumSize(1120, 640);
    resize(1500, 940);
    setDockOptions(QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
    buildInterface();
    refreshViews();
    refresh_timer_.setInterval(100);
    connect(&refresh_timer_, &QTimer::timeout, this, [this] {
        collectWaveformResults();
        refreshTransport();
        updateTimeline();
    });
    refresh_timer_.start();
}

DesktopMainWindow::~DesktopMainWindow() {
    refresh_timer_.stop();
    if (application_) {
        if (application_->is_recording()) (void)application_->stop_audio_recording();
        (void)application_->stop();
    }
}

void DesktopMainWindow::buildInterface() {
    setStyleSheet(QStringLiteral(R"(
        QMainWindow, QWidget {
            background: #0c0c0d;
            color: #ededf0;
            font-family: "Segoe UI";
            font-size: 13px;
        }
        QWidget#Header { background: #0c0c0d; border-bottom: 1px solid rgba(255,255,255,.10); }
        QWidget#Navigation { background: #121214; border-right: 1px solid rgba(255,255,255,.10); }
        QWidget#Inspector { background: #121214; border-left: 1px solid rgba(255,255,255,.10); }
        QWidget#Transport { background: #121214; border-top: 1px solid rgba(255,255,255,.10); }
        QLabel#Brand { font-size: 14px; font-weight: 700; letter-spacing: 2px; }
        QLabel#PageTitle { font-size: 26px; font-weight: 650; color: #ededf0; }
        QLabel#PageSubtitle { color: #a4a4ad; font-size: 13px; }
        QLabel#SectionTitle { font-size: 15px; font-weight: 650; }
        QLabel#Muted { color: #a4a4ad; }
        QLabel#Value { color: #ededf0; font-weight: 600; }
        QLabel#Version { color: #ffb547; border: 1px solid rgba(255,181,71,.35); border-radius: 9px; padding: 2px 8px; }
        QFrame#PanelCard, QFrame#InspectorCard {
            background: #121214; border: 1px solid rgba(255,255,255,.10); border-radius: 5px;
        }
        QPushButton {
            background: #232327; color: #ededf0; border: 1px solid rgba(255,255,255,.20);
            border-radius: 4px; padding: 7px 13px; min-height: 18px;
        }
        QPushButton:hover { background: #303035; }
        QPushButton:pressed { padding-top: 8px; padding-bottom: 6px; }
        QPushButton:disabled { color: #6c6c73; background: #171719; }
        QPushButton[primary="true"] { background: #ffb547; color: #1b1306; border-color: #ffb547; font-weight: 650; }
        QPushButton[primary="true"]:hover { background: #ffc468; }
        QToolButton[nav="true"] {
            background: transparent; border: 0; border-radius: 0; color: #a4a4ad;
            min-height: 58px; padding: 5px 2px; font-size: 11px;
        }
        QToolButton[nav="true"]:checked { color: #ededf0; background: #1a1a1d; border-left: 3px solid #ffb547; }
        QLineEdit, QDoubleSpinBox, QSpinBox, QComboBox {
            background: #0c0c0d; color: #ededf0; border: 1px solid rgba(255,255,255,.18);
            border-radius: 3px; padding: 5px 7px; min-height: 20px;
        }
        QComboBox::drop-down { border: 0; width: 22px; }
        QComboBox QAbstractItemView { background: #1a1a1d; selection-background-color: #49330d; }
        QSlider::groove:horizontal { height: 4px; background: #303035; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #ffb547; border-radius: 2px; }
        QSlider::handle:horizontal { width: 12px; margin: -5px 0; border-radius: 6px; background: #ededf0; }
        QSlider::groove:vertical { width: 5px; background: #303035; border-radius: 2px; }
        QSlider::sub-page:vertical { background: #ffb547; }
        QSlider::add-page:vertical { background: #303035; }
        QSlider::handle:vertical { height: 13px; margin: 0 -5px; border-radius: 6px; background: #ededf0; }
        QTableWidget { background: #121214; alternate-background-color: #1a1a1d; gridline-color: rgba(255,255,255,.08); border: 1px solid rgba(255,255,255,.10); }
        QHeaderView::section { background: #1a1a1d; color: #a4a4ad; border: 0; border-bottom: 1px solid rgba(255,255,255,.12); padding: 7px; }
        QScrollBar:vertical, QScrollBar:horizontal { background: #121214; width: 11px; height: 11px; margin: 0; }
        QScrollBar::handle:vertical, QScrollBar::handle:horizontal { background: #303035; border-radius: 4px; min-height: 26px; min-width: 26px; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QSplitter::handle { background: rgba(255,255,255,.10); width: 1px; height: 1px; }
        QProgressBar { border: 0; background: #303035; border-radius: 2px; height: 5px; text-align: center; }
        QProgressBar::chunk { background: #35c9b8; border-radius: 2px; }
        QProgressBar#LevelMeter { height: 7px; background: #232327; border: 0; border-radius: 2px; }
        QProgressBar#LevelMeter::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #35c9b8, stop:.52 #35c9b8, stop:.76 #ffb547, stop:.90 #ff7a45, stop:1 #ff4d5e); border-radius: 2px; }
        QDial { background: qradialgradient(cx:.35,cy:.30,r:1,stop:0 #46464d,stop:.70 #1c1c20); color: #ededf0; border: 1px solid rgba(255,255,255,.20); }
        QCheckBox { spacing: 7px; }
    )"));

    root_ = new QWidget(this);
    auto* root_layout = new QVBoxLayout(root_);
    root_layout->setContentsMargins(0, 0, 0, 0);
    root_layout->setSpacing(0);

    header_ = new QWidget(root_);
    header_->setObjectName("Header");
    header_->setFixedHeight(38);
    buildHeader(header_);
    root_layout->addWidget(header_);

    auto* workspace = new QSplitter(Qt::Horizontal, root_);
    workspace->setHandleWidth(1);

    navigation_ = new QWidget(workspace);
    navigation_->setObjectName("Navigation");
    navigation_->setMinimumWidth(78);
    navigation_->setMaximumWidth(82);
    buildNavigation(navigation_);
    workspace->addWidget(navigation_);

    pages_ = new QStackedWidget(workspace);
    pages_->setMinimumWidth(420);
    workspace->addWidget(pages_);

    inspector_ = new QWidget(workspace);
    inspector_->setObjectName("Inspector");
    inspector_->setMinimumWidth(260);
    inspector_->setMaximumWidth(420);
    workspace->addWidget(inspector_);

    workspace->setStretchFactor(0, 0);
    workspace->setStretchFactor(1, 1);
    workspace->setStretchFactor(2, 0);
    workspace->setSizes({80, 1116, 304});
    root_layout->addWidget(workspace, 1);

    transport_ = new QWidget(root_);
    transport_->setObjectName("Transport");
    transport_->setFixedHeight(88);
    buildTransport(transport_);
    root_layout->addWidget(transport_);

    setCentralWidget(root_);
    buildInspector();
    buildPages();
}

void DesktopMainWindow::buildHeader(QWidget* parent) {
    auto* layout = new QHBoxLayout(parent);
    layout->setContentsMargins(14, 0, 8, 0);
    layout->setSpacing(12);
    auto* logo = new LogoMark(parent);
    layout->addWidget(logo);
    auto* brand = new QLabel(QStringLiteral("VM SOUND"), parent);
    brand->setObjectName("Brand");
    layout->addWidget(brand);
    layout->addStretch(1);
    project_title_ = new QLabel(parent);
    project_title_->setObjectName("Muted");
    layout->addWidget(project_title_, 0, Qt::AlignCenter);
    auto* version = new QLabel(QStringLiteral("0.1.5"), parent);
    version->setObjectName("Version");
    layout->addWidget(version);
    inspector_toggle_ = new QToolButton(parent);
    inspector_toggle_->setText(QStringLiteral("▥"));
    inspector_toggle_->setToolTip(QStringLiteral("Mostrar ou ocultar propriedades"));
    inspector_toggle_->setCheckable(true);
    inspector_toggle_->setChecked(true);
    inspector_toggle_->setFixedSize(34, 30);
    connect(inspector_toggle_, &QToolButton::toggled, this, [this](bool visible) {
        inspector_->setVisible(visible);
    });
    layout->addWidget(inspector_toggle_);
}

void DesktopMainWindow::buildNavigation(QWidget* parent) {
    auto* layout = new QVBoxLayout(parent);
    layout->setContentsMargins(0, 8, 0, 8);
    layout->setSpacing(3);
    const std::array<QString, 7> labels{
        QStringLiteral("Projeto"), QStringLiteral("Editor"), QStringLiteral("Mixer"),
        QStringLiteral("Mídia"), QStringLiteral("Efeitos"), QStringLiteral("Exportar"),
        QStringLiteral("Motor")
    };
    for (std::size_t index = 0; index < labels.size(); ++index) {
        auto* button = new QToolButton(parent);
        button->setProperty("nav", true);
        button->setCheckable(true);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize(QSize(22, 22));
        button->setIcon(makeNavigationIcon(index));
        button->setText(labels[index]);
        button->setMinimumHeight(66);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        nav_buttons_[index] = button;
        layout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, index] {
            navigate(static_cast<Page>(index));
        });
    }

    auto* separator = new QFrame(parent);
    separator->setFrameShape(QFrame::HLine);
    separator->setStyleSheet("color:rgba(255,255,255,.10);margin:5px 14px;");
    layout->addWidget(separator);
    auto* soon_title = new QLabel(QStringLiteral("Em breve"), parent);
    soon_title->setAlignment(Qt::AlignCenter);
    soon_title->setStyleSheet("color:#8a8a93;font-size:10px;letter-spacing:.8px;");
    layout->addWidget(soon_title);
    const std::array<QString, 3> upcoming{
        QStringLiteral("Separação por IA"),
        QStringLiteral("Áudio espacial"),
        QStringLiteral("Masterização")
    };
    const std::array<QString, 3> upcoming_icons{
        QStringLiteral("✦"), QStringLiteral("◎"), QStringLiteral("◉")
    };
    for (std::size_t index = 0; index < upcoming.size(); ++index) {
        auto* button = new QToolButton(parent);
        button->setText(upcoming_icons[index]);
        button->setToolTip(upcoming[index] + QStringLiteral(": ainda não disponível no motor."));
        button->setEnabled(false);
        button->setFixedHeight(38);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet("color:#6c6c73;background:transparent;border:0;font-size:17px;");
        layout->addWidget(button);
    }
    layout->addStretch(1);
    nav_buttons_[0]->setChecked(true);
}

void DesktopMainWindow::buildTransport(QWidget* parent) {
    auto* outer = new QVBoxLayout(parent);
    outer->setContentsMargins(12, 8, 14, 8);
    outer->setSpacing(5);

    transport_progress_ = new QProgressBar(parent);
    transport_progress_->setObjectName("TransportProgress");
    transport_progress_->setRange(0, 1000);
    transport_progress_->setValue(0);
    transport_progress_->setTextVisible(false);
    transport_progress_->setFixedHeight(2);
    transport_progress_->setStyleSheet(QStringLiteral(
        "QProgressBar#TransportProgress { border:0; background:transparent; }"
        "QProgressBar#TransportProgress::chunk { background:#ffb547; border:0; }"));
    outer->addWidget(transport_progress_);

    auto* row = new QHBoxLayout;
    row->setSpacing(12);
    auto* left = new QHBoxLayout;
    auto* start = makeButton(QStringLiteral("⏮"), false, parent);
    start->setFixedSize(42, 42);
    start->setStyleSheet("border:0;background:transparent;border-radius:21px;color:#a4a4ad;font-size:17px;");
    start->setToolTip(QStringLiteral("Ir ao início"));
    connect(start, &QPushButton::clicked, this, [this] { setPlayheadFrame(0U); });
    left->addWidget(start);

    play_button_ = makeButton(QStringLiteral("▶"), true, parent);
    play_button_->setFixedSize(54, 54);
    play_button_->setStyleSheet("border:0;border-radius:27px;background:#ffb547;color:#1b1306;font-size:22px;font-weight:700;");
    play_button_->setToolTip(QStringLiteral("Tocar ou pausar"));
    connect(play_button_, &QPushButton::clicked, this, [this] { startOrPausePlayback(); });
    left->addWidget(play_button_);

    auto* stop = makeButton(QStringLiteral("■"), false, parent);
    stop->setFixedSize(42, 42);
    stop->setStyleSheet("border:0;background:transparent;border-radius:21px;color:#a4a4ad;font-size:16px;");
    connect(stop, &QPushButton::clicked, this, [this] { stopPlayback(); });
    left->addWidget(stop);

    record_button_ = makeButton(QStringLiteral("●"), false, parent);
    record_button_->setStyleSheet("color:#ff4d5e;font-size:19px;font-weight:700;");
    record_button_->setFixedSize(42, 42);
    record_button_->setStyleSheet("border:0;background:transparent;border-radius:21px;color:#ff4d5e;font-size:19px;font-weight:700;");
    connect(record_button_, &QPushButton::clicked, this, [this] {
        if (application_->is_recording()) stopRecording();
        else startRecording();
    });
    left->addWidget(record_button_);
    row->addLayout(left);

    auto* clock_box = new QVBoxLayout;
    clock_box->setSpacing(4);
    auto* time_row = new QHBoxLayout;
    time_row->setSpacing(10);
    time_row->setAlignment(Qt::AlignCenter);
    transport_clock_ = new QLabel("00:00.000", parent);
    transport_clock_->setStyleSheet("font-family:'Segoe UI';font-size:38px;font-weight:650;letter-spacing:.3px;");
    transport_total_ = new QLabel("/ 00:00.000", parent);
    transport_total_->setStyleSheet("font-family:'Segoe UI';font-size:18px;color:#8a8a93;font-weight:400;");
    time_row->addWidget(transport_clock_);
    time_row->addWidget(transport_total_);
    clock_box->addLayout(time_row);
    transport_state_ = new QLabel("120 BPM   •   48 kHz   •   Parado", parent);
    transport_state_->setObjectName("Muted");
    transport_state_->setAlignment(Qt::AlignCenter);
    clock_box->addWidget(transport_state_);
    row->addLayout(clock_box, 1);

    auto* right = new QHBoxLayout;
    right->setSpacing(12);
    auto* meter_pair = new QVBoxLayout;
    meter_pair->setSpacing(4);
    master_left_ = makeMeter(parent);
    master_right_ = makeMeter(parent);
    meter_pair->addWidget(master_left_);
    meter_pair->addWidget(master_right_);
    right->addLayout(meter_pair);
    output_peak_ = new QLabel("Pico −∞ dB\nRMS −∞ dB", parent);
    output_peak_->setObjectName("Muted");
    right->addWidget(output_peak_);
    row->addLayout(right);
    outer->addLayout(row);
}

void DesktopMainWindow::buildPages() {
    while (pages_->count() > 0) {
        auto* old = pages_->widget(0);
        pages_->removeWidget(old);
        old->deleteLater();
    }
    pages_->addWidget(buildProjectPage());
    pages_->addWidget(buildEditorPage());
    pages_->addWidget(buildMediaPage());
    pages_->addWidget(buildEffectsPage());
    pages_->addWidget(buildExportPage());
    pages_->addWidget(buildEnginePage());
    navigate(Page::Project);
}

QWidget* DesktopMainWindow::buildProjectPage() {
    const auto snapshot = projectSnapshot();
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(34, 42, 34, 38);
    layout->setSpacing(0);

    auto* title = new QLabel(qstr(snapshot.name), content);
    title->setWordWrap(true);
    QFont title_font(QStringLiteral("Segoe UI"));
    title_font.setPixelSize(56);
    title_font.setWeight(QFont::DemiBold);
    title->setFont(title_font);
    title->setStyleSheet("color:#ededf0; letter-spacing:-.3px;");
    layout->addWidget(title);

    std::size_t region_count = 0U;
    for (const auto& track : snapshot.tracks) {
        region_count += track.regions.size();
    }
    const double sample_rate = std::max(
        1.0, static_cast<double>(snapshot.settings.sample_rate));
    const double duration_seconds =
        static_cast<double>(projectDurationFrames(snapshot)) / sample_rate;
    const QString summary = snapshot.tracks.empty()
        ? QString("Projeto vazio, %1 BPM, %2 kHz.")
            .arg(snapshot.settings.tempo_bpm, 0, 'f', 0)
            .arg(sample_rate / 1000.0, 0, 'f', 1)
        : QString("%1 faixa(s), %2 região(ões), %3, %4 BPM, %5 kHz.")
            .arg(static_cast<qulonglong>(snapshot.tracks.size()))
            .arg(static_cast<qulonglong>(region_count))
            .arg(fmtTime(duration_seconds))
            .arg(snapshot.settings.tempo_bpm, 0, 'f', 0)
            .arg(sample_rate / 1000.0, 0, 'f', 1);

    auto* summary_label = new QLabel(summary, content);
    summary_label->setObjectName("Muted");
    summary_label->setStyleSheet("font-size:15px;color:#a4a4ad;margin-top:8px;");
    summary_label->setWordWrap(true);
    layout->addWidget(summary_label);

    auto* actions = new QWidget(content);
    auto* action_layout = new QHBoxLayout(actions);
    action_layout->setContentsMargins(0, 20, 0, 0);
    action_layout->setSpacing(10);

    auto* continue_button = makeButton(QStringLiteral("Continuar no editor"), true, actions);
    auto* open_button = makeButton(QStringLiteral("Abrir áudio"), false, actions);
    auto* new_button = makeButton(QStringLiteral("Nova sessão"), false, actions);
    auto* save_button = makeButton(QStringLiteral("Salvar sessão"), false, actions);
    action_layout->addWidget(continue_button);
    action_layout->addWidget(open_button);
    action_layout->addWidget(new_button);
    action_layout->addWidget(save_button);
    action_layout->addStretch(1);
    layout->addWidget(actions);

    connect(continue_button, &QPushButton::clicked, this,
        [this] { navigate(Page::Editor); });
    connect(open_button, &QPushButton::clicked, this,
        [this] { openAudioAsSession(); });
    connect(new_button, &QPushButton::clicked, this,
        [this] { newSession(); });
    connect(save_button, &QPushButton::clicked, this,
        [this] { saveProject(); });

    overview_ribbon_ = new ProjectOverviewRibbon(content);
    overview_ribbon_->setFixedHeight(168);
    overview_ribbon_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* ribbon_spacing = new QWidget(content);
    ribbon_spacing->setFixedHeight(26);
    layout->addWidget(ribbon_spacing);
    layout->addWidget(overview_ribbon_);
    refreshProjectOverviewRibbon();

    auto* columns = new QHBoxLayout;
    columns->setContentsMargins(0, 30, 0, 0);
    columns->setSpacing(44);

    auto add_column = [content](const QString& heading,
                                const std::vector<QString>& entries) {
        auto* column = new QWidget(content);
        auto* column_layout = new QVBoxLayout(column);
        column_layout->setContentsMargins(0, 0, 0, 0);
        column_layout->setSpacing(0);

        auto* heading_label = new QLabel(heading, column);
        heading_label->setStyleSheet(
            "font-size:15px;font-weight:650;color:#ededf0;margin-bottom:3px;");
        column_layout->addWidget(heading_label);

        for (const auto& entry : entries) {
            auto* item = new QLabel(QStringLiteral("•  ") + entry, column);
            item->setObjectName("Muted");
            item->setWordWrap(true);
            item->setStyleSheet(
                "color:#a4a4ad;border-top:1px solid rgba(255,255,255,.10);"
                "padding:7px 0;font-size:13px;");
            column_layout->addWidget(item);
        }
        column_layout->addStretch(1);
        return column;
    };

    auto* features = add_column(QStringLiteral("O que o motor já oferece"), {
        QStringLiteral("Projetos versionados em JSON, com validação e salvamento seguro."),
        QStringLiteral("Timeline multipista com regiões de áudio, movimentação, cortes e fades."),
        QStringLiteral("Mixer por faixa com ganho, pan, mudo, solo e medidores de nível."),
        QStringLiteral("EQ paramétrico de 8 bandas e compressor estéreo por faixa."),
        QStringLiteral("Importação de mídia, gravação pela entrada WASAPI e exportação WAV.")
    });
    auto* connected = add_column(QStringLiteral("Controles ligados ao aplicativo"), {
        QStringLiteral("As alterações de faixas, regiões e parâmetros são aplicadas ao projeto C++."),
        QStringLiteral("Reprodução, pausa, gravação, importação e exportação usam serviços nativos do Windows."),
        QStringLiteral("A timeline usa análise de waveform em segundo plano e não bloqueia o callback de áudio."),
        QStringLiteral("Separação por IA, Voice Lab, áudio espacial e masterização avançada ainda não estão disponíveis nesta versão.")
    });
    columns->addWidget(features, 1);
    columns->addWidget(connected, 1);
    layout->addLayout(columns);

    scroll->setWidget(content);
    outer->addWidget(scroll, 1);
    return page;
}

QWidget* DesktopMainWindow::buildEditorPage() {
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* toolbar = new QWidget(page);
    editor_toolbar_ = toolbar;
    toolbar->setStyleSheet("background:#121214;border-bottom:1px solid rgba(255,255,255,.10);");
    toolbar->setFixedHeight(46);
    auto* row = new QHBoxLayout(toolbar);
    row->setContentsMargins(14, 0, 14, 0);
    row->setSpacing(8);
    auto* add = makeButton(QStringLiteral("+  Adicionar faixa"), false, toolbar);
    auto* import = makeButton(QStringLiteral("Importar áudio"), false, toolbar);
    row->addWidget(add);
    row->addWidget(import);
    row->addStretch(1);
    auto* zoom_out = makeButton(QStringLiteral("−"), false, toolbar);
    auto* zoom_fit = makeButton(QStringLiteral("Ajustar"), false, toolbar);
    auto* zoom_in = makeButton(QStringLiteral("+"), false, toolbar);
    row->addWidget(zoom_out);
    row->addWidget(zoom_fit);
    row->addWidget(zoom_in);
    mixer_toggle_ = makeButton(QStringLiteral("Mixer  ▾"), false, toolbar);
    row->addWidget(mixer_toggle_);
    connect(add, &QPushButton::clicked, this, [this] { addTrack(); });
    connect(import, &QPushButton::clicked, this, [this] { importAudio(); });
    connect(zoom_out, &QPushButton::clicked, this, [this] {
        if (timeline_) timeline_->zoom(0.8);
    });
    connect(zoom_in, &QPushButton::clicked, this, [this] {
        if (timeline_) timeline_->zoom(1.25);
    });
    connect(zoom_fit, &QPushButton::clicked, this, [this] {
        if (timeline_) timeline_->fitZoom();
        updateTimeline();
    });
    outer->addWidget(toolbar);

    auto* timeline_scroll = new QScrollArea(page);
    timeline_scroll_ = timeline_scroll;
    timeline_scroll->setObjectName("TimelineScroll");
    timeline_scroll->setFrameShape(QFrame::NoFrame);
    timeline_scroll->setWidgetResizable(false);
    timeline_ = new TimelineCanvas;
    timeline_scroll->setWidget(timeline_);
    outer->addWidget(timeline_scroll, 1);

    mixer_panel_ = new QWidget(page);
    mixer_panel_->setObjectName("MixerPanel");
    mixer_panel_->setMinimumHeight(250);
    mixer_panel_->setMaximumHeight(340);
    mixer_panel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    mixer_panel_->setStyleSheet("background:#121214;border-top:1px solid rgba(255,255,255,.20);");
    auto* mixer_layout = new QVBoxLayout(mixer_panel_);
    mixer_layout->setContentsMargins(12, 10, 12, 10);
    mixer_layout->setSpacing(7);
    auto* mixer_title = new QLabel(QStringLiteral("MIXER"), mixer_panel_);
    mixer_title->setStyleSheet("color:#a4a4ad;font-size:11px;font-weight:700;letter-spacing:1.2px;");
    mixer_layout->addWidget(mixer_title);
    auto* mixer_scroll = new QScrollArea(mixer_panel_);
    mixer_scroll->setFrameShape(QFrame::NoFrame);
    mixer_scroll->setWidgetResizable(false);
    auto* mixer_content = new QWidget;
    auto* strips = new QHBoxLayout(mixer_content);
    strips->setContentsMargins(0, 2, 0, 2);
    strips->setSpacing(6);

    const auto snapshot = projectSnapshot();
    track_meters_.clear();
    for (const auto& track : snapshot.tracks) {
        auto* strip = new QFrame(mixer_content);
        strip->setObjectName("PanelCard");
        strip->setFixedWidth(98);
        auto* strip_layout = new QVBoxLayout(strip);
        strip_layout->setContentsMargins(8, 10, 8, 8);
        strip_layout->setSpacing(6);
        auto* name = new QLabel(qstr(track.name), strip);
        name->setAlignment(Qt::AlignCenter);
        name->setStyleSheet("font-weight:650;");
        name->setToolTip(qstr(track.name));
        strip_layout->addWidget(name);

        auto* pan_label = new QLabel(QString("Pan %1").arg(track.pan, 0, 'f', 2), strip);
        pan_label->setObjectName("Muted");
        pan_label->setAlignment(Qt::AlignCenter);
        strip_layout->addWidget(pan_label);
        auto* pan = new QDial(strip);
        pan->setRange(-100, 100);
        pan->setValue(static_cast<int>(std::round(track.pan * 100.0F)));
        pan->setNotchesVisible(false);
        pan->setWrapping(false);
        pan->setFixedSize(44, 44);
        pan->setToolTip(QStringLiteral("Pan: ") + QString::number(track.pan, 'f', 2));
        strip_layout->addWidget(pan, 0, Qt::AlignHCenter);
        connect(pan, &QDial::valueChanged, this, [this, id = track.id, pan_label, pan](int value) {
            const float pan_value = static_cast<float>(value) / 100.0F;
            setTrackPan(id, pan_value);
            pan_label->setText(QString("Pan %1").arg(static_cast<double>(pan_value), 0, 'f', 2));
            pan->setToolTip(QStringLiteral("Pan: ") + QString::number(pan_value, 'f', 2));
        });

        auto* fader_row = new QHBoxLayout;
        fader_row->setSpacing(6);
        auto* fader = new QSlider(Qt::Vertical, strip);
        fader->setRange(-9000, 1200);
        fader->setValue(static_cast<int>(std::round(track.gain_db * 100.0F)));
        fader->setMinimumHeight(112);
        auto* gain = new QLabel(dbText(track.gain_db), strip);
        gain->setAlignment(Qt::AlignCenter);

        auto* meter_pair = new QWidget(strip);
        auto* meter_layout = new QHBoxLayout(meter_pair);
        meter_layout->setContentsMargins(0, 0, 0, 0);
        meter_layout->setSpacing(3);
        auto* meter_left = new TrackLevelMeter(meter_pair);
        auto* meter_right = new TrackLevelMeter(meter_pair);
        meter_layout->addWidget(meter_left);
        meter_layout->addWidget(meter_right);
        track_meters_.insert_or_assign(
            track.id, std::array<TrackLevelMeter*, 2>{meter_left, meter_right});

        fader_row->addStretch(1);
        fader_row->addWidget(fader);
        fader_row->addWidget(meter_pair);
        fader_row->addWidget(gain);
        fader_row->addStretch(1);
        strip_layout->addLayout(fader_row, 1);
        connect(fader, &QSlider::valueChanged, this, [this, id = track.id, gain](int value) {
            setTrackGain(id, static_cast<float>(value) / 100.0F);
            gain->setText(dbText(static_cast<float>(value) / 100.0F));
        });
        connect(fader, &QSlider::sliderReleased, this, [this] { saveProject(); });

        auto* buttons = new QHBoxLayout;
        auto* mute = makeButton(track.muted ? "M  ON" : "M", false, strip);
        auto* solo = makeButton(track.solo ? "S  ON" : "S", false, strip);
        mute->setCheckable(true);
        solo->setCheckable(true);
        mute->setChecked(track.muted);
        solo->setChecked(track.solo);
        buttons->addWidget(mute);
        buttons->addWidget(solo);
        strip_layout->addLayout(buttons);
        connect(mute, &QPushButton::toggled, this, [this, id = track.id, mute](bool value) {
            setTrackMute(id, value);
            mute->setText(value ? "M  ON" : "M");
            saveProject();
        });
        connect(solo, &QPushButton::toggled, this, [this, id = track.id, solo](bool value) {
            setTrackSolo(id, value);
            solo->setText(value ? "S  ON" : "S");
            saveProject();
        });
        strips->addWidget(strip);
    }

    auto* master = new QFrame(mixer_content);
    master->setObjectName("PanelCard");
    master->setFixedWidth(150);
    auto* master_layout = new QVBoxLayout(master);
    master_layout->setContentsMargins(8, 10, 8, 8);
    master_layout->setSpacing(6);
    auto* master_name = new QLabel(QStringLiteral("SAÍDA PRINCIPAL"), master);
    master_name->setAlignment(Qt::AlignCenter);
    master_name->setStyleSheet("font-weight:700;font-size:10px;color:#ffb547;");
    master_layout->addWidget(master_name);
    const auto master_gain = application_->master_gain_db().value_or(0.0F);
    auto* master_pan = new QLabel(QString("Pan %1").arg(application_->master_pan().value_or(0.0F), 0, 'f', 2), master);
    master_pan->setAlignment(Qt::AlignCenter);
    master_pan->setObjectName("Muted");
    master_layout->addWidget(master_pan);
    auto* master_pan_dial = new QDial(master);
    master_pan_dial->setRange(-100, 100);
    master_pan_dial->setValue(static_cast<int>(application_->master_pan().value_or(0.0F) * 100.0F));
    master_pan_dial->setNotchesVisible(false);
    master_pan_dial->setWrapping(false);
    master_pan_dial->setFixedSize(44, 44);
    master_layout->addWidget(master_pan_dial, 0, Qt::AlignHCenter);
    connect(master_pan_dial, &QDial::valueChanged, this, [this, master_pan](int value) {
        const float pan_value = static_cast<float>(value) / 100.0F;
        setMasterPan(pan_value);
        master_pan->setText(QString("Pan %1").arg(static_cast<double>(pan_value), 0, 'f', 2));
    });
    auto* master_fader = new QSlider(Qt::Vertical, master);
    master_fader->setRange(-9000, 1200);
    master_fader->setValue(static_cast<int>(master_gain * 100.0F));
    master_fader->setMinimumHeight(112);
    master_layout->addWidget(master_fader, 1, Qt::AlignHCenter);
    connect(master_fader, &QSlider::valueChanged, this, [this](int value) {
        setMasterGain(static_cast<float>(value) / 100.0F);
    });
    connect(master_fader, &QSlider::sliderReleased, this, [this] { saveProject(); });
    auto* master_mute = makeButton(application_->master_muted().value_or(false) ? "M  ON" : "M", false, master);
    master_mute->setCheckable(true);
    master_mute->setChecked(application_->master_muted().value_or(false));
    master_layout->addWidget(master_mute);
    connect(master_mute, &QPushButton::toggled, this, [this, master_mute](bool value) {
        setMasterMute(value);
        master_mute->setText(value ? "M  ON" : "M");
        saveProject();
    });

    strips->addWidget(master);
    strips->addStretch(1);
    mixer_content->setLayout(strips);
    mixer_content->adjustSize();
    mixer_scroll->setWidget(mixer_content);
    mixer_layout->addWidget(mixer_scroll, 1);
    outer->addWidget(mixer_panel_);
    mixer_panel_->setVisible(mixer_visible_);
    connect(mixer_toggle_, &QPushButton::clicked, this, [this] {
        mixer_visible_ = !mixer_visible_;
        mixer_panel_->setVisible(mixer_visible_);
        mixer_toggle_->setText(mixer_visible_ ? "Mixer  ▾" : "Mixer  ▴");
    });

    timeline_->onTrackSelected = [this](const std::string& id) {
        selectTrack(id);
    };
    timeline_->onRegionSelected = [this](
        const std::string& track_id, const std::string& region_id) {
        selectRegion(track_id, region_id);
    };
    timeline_->onRegionChanged = [this](
        const std::string& track_id,
        const projects::ClipRegionDefinition&,
        const projects::ClipRegionDefinition& edited) {
        return commitRegionEdit(track_id, edited);
    };
    timeline_->onMuteChanged = [this](const std::string& id, bool value) {
        setTrackMute(id, value);
        saveProject();
        updateTimeline();
    };
    timeline_->onSoloChanged = [this](const std::string& id, bool value) {
        setTrackSolo(id, value);
        saveProject();
        updateTimeline();
    };
    timeline_->onSeek = [this](double seconds) {
        const auto snapshot = projectSnapshot();
        setPlayheadFrame(static_cast<std::uint64_t>(
            std::max(0.0, seconds) * snapshot.settings.sample_rate));
    };

    updateTimeline();
    return page;
}

QWidget* DesktopMainWindow::buildMediaPage() {
    const auto snapshot = projectSnapshot();

    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(makeHeading(
        QStringLiteral("Mídia"),
        QStringLiteral("Importe WAV, AIFF, MP3, AAC/ADTS, M4A/MP4, WMA/ASF, FLAC e contêineres 3GP compatíveis com os decodificadores desta versão. Alguns codecs dependem dos componentes do Windows Media Foundation instalados.")));

    auto* dropzone = new AudioImportDropZone(page);
    dropzone->setObjectName("MediaDropzone");
    dropzone->setMinimumHeight(92);
    dropzone->setStyleSheet(QStringLiteral(
        "QFrame#MediaDropzone {"
        "background:transparent;"
        "border:1px dashed rgba(255,255,255,.20);"
        "border-radius:6px;"
        "}"
        "QFrame#MediaDropzone[dragActive=\"true\"] {"
        "background:rgba(255,181,71,.06);"
        "border:1px dashed #ffb547;"
        "}"));

    auto* drop_layout = new QHBoxLayout(dropzone);
    drop_layout->setContentsMargins(22, 16, 22, 16);
    drop_layout->setSpacing(14);
    drop_layout->addWidget(new MediaWaveGlyph(dropzone));

    auto* drop_text = new QWidget(dropzone);
    auto* drop_text_layout = new QVBoxLayout(drop_text);
    drop_text_layout->setContentsMargins(0, 0, 0, 0);
    drop_text_layout->setSpacing(3);
    auto* drop_title = new QLabel(QStringLiteral("Importe um arquivo de áudio"), drop_text);
    drop_title->setStyleSheet("font-weight:650;color:#ededf0;");
    auto* drop_description = new QLabel(
        QStringLiteral("Os arquivos importados são copiados para a pasta de mídia e decodificados pelo motor nativo. Arraste arquivos do Explorador do Windows para esta área."),
        drop_text);
    drop_description->setObjectName("Muted");
    drop_description->setWordWrap(true);
    drop_text_layout->addWidget(drop_title);
    drop_text_layout->addWidget(drop_description);
    drop_layout->addWidget(drop_text, 1);

    auto* import = makeButton(QStringLiteral("Adicionar áudio"), false, dropzone);
    auto* open_as_session = makeButton(
        QStringLiteral("Abrir como nova sessão"), true, dropzone);
    drop_layout->addWidget(import, 0, Qt::AlignVCenter);
    drop_layout->addWidget(open_as_session, 0, Qt::AlignVCenter);
    connect(import, &QPushButton::clicked, this, [this] { importAudio(); });
    connect(open_as_session, &QPushButton::clicked, this,
        [this] { openAudioAsSession(); });
    dropzone->onFilesDropped = [this](const std::vector<std::filesystem::path>& files) {
        for (const auto& path : files) {
            importAudioPath(path);
        }
    };

    auto* drop_spacing = new QWidget(page);
    drop_spacing->setFixedHeight(18);
    auto* drop_container = new QWidget(page);
    auto* drop_container_layout = new QHBoxLayout(drop_container);
    drop_container_layout->setContentsMargins(34, 0, 34, 0);
    drop_container_layout->setSpacing(0);
    drop_container_layout->addWidget(dropzone);
    outer->addWidget(drop_spacing);
    outer->addWidget(drop_container);

    auto* table_scroll = new QScrollArea(page);
    table_scroll->setWidgetResizable(true);
    table_scroll->setFrameShape(QFrame::NoFrame);
    table_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* table_host = new QWidget;
    auto* table_layout = new QVBoxLayout(table_host);
    table_layout->setContentsMargins(34, 12, 34, 34);
    table_layout->setSpacing(0);

    if (snapshot.assets.empty()) {
        auto* empty = new QLabel(
            QStringLiteral("Nenhuma mídia no projeto ainda."), table_host);
        empty->setObjectName("Muted");
        empty->setStyleSheet("color:#8a8a93;padding-top:22px;");
        table_layout->addWidget(empty);
        table_layout->addStretch(1);
    } else {
        auto* table = new QTableWidget(table_host);
        table->setObjectName("MediaLibraryTable");
        table->setColumnCount(6);
        table->setHorizontalHeaderLabels({
            QStringLiteral("Arquivo"),
            QStringLiteral("Usado em"),
            QStringLiteral("Duração"),
            QStringLiteral("Canais"),
            QStringLiteral("Taxa"),
            QStringLiteral("Situação")
        });
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        for (int column = 2; column < 6; ++column) {
            table->horizontalHeader()->setSectionResizeMode(
                column, QHeaderView::ResizeToContents);
        }
        table->verticalHeader()->setVisible(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setShowGrid(false);
        table->setAlternatingRowColors(false);
        table->setWordWrap(false);
        table->setMinimumHeight(190);
        table->setRowCount(static_cast<int>(snapshot.assets.size()));

        for (std::size_t index = 0; index < snapshot.assets.size(); ++index) {
            const auto& asset = snapshot.assets[index];
            const auto filename = std::filesystem::path(
                asset.relative_path).filename().string();

            std::vector<std::string> users;
            for (const auto& track : snapshot.tracks) {
                const bool used = std::any_of(
                    track.regions.begin(), track.regions.end(),
                    [&asset](const auto& region) {
                        return region.asset_id == asset.id;
                    });
                if (used) users.push_back(track.name);
            }

            const auto row = static_cast<int>(index);
            auto* file_item = new QTableWidgetItem(qstr(filename));
            file_item->setToolTip(qstr(asset.relative_path));
            table->setItem(row, 0, file_item);

            QString used_text = QStringLiteral("Nenhuma faixa");
            if (!users.empty()) {
                QStringList names;
                names.reserve(static_cast<qsizetype>(users.size()));
                for (const auto& name : users) names.push_back(qstr(name));
                used_text = names.join(QStringLiteral(", "));
            }
            table->setItem(row, 1, new QTableWidgetItem(used_text));
            table->setItem(row, 2, new QTableWidgetItem(fmtTime(asset.duration_seconds)));
            table->setItem(row, 3, new QTableWidgetItem(
                asset.channels == 1U ? QStringLiteral("Mono")
                : asset.channels == 2U ? QStringLiteral("Estéreo")
                : QString("%1 canais").arg(asset.channels)));
            table->setItem(row, 4, new QTableWidgetItem(
                QString("%1 Hz").arg(asset.source_sample_rate)));

            auto* status = new QTableWidgetItem(QStringLiteral("Carregado pelo motor"));
            status->setForeground(QColor("#35c9b8"));
            table->setItem(row, 5, status);
            table->setRowHeight(row, 42);
        }

        table_layout->addWidget(table);
        table_layout->addStretch(1);
    }

    table_scroll->setWidget(table_host);
    outer->addWidget(table_scroll, 1);
    return page;
}

QWidget* DesktopMainWindow::buildEffectsPage() {
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(makeHeading(
        QStringLiteral("Efeitos"),
        QStringLiteral("Equalizador paramétrico de 8 bandas e compressor processados pelo motor de áudio C++.")));

    const auto snapshot = projectSnapshot();
    auto* controls = new QWidget(page);
    auto* controls_layout = new QHBoxLayout(controls);
    controls_layout->setContentsMargins(34, 0, 34, 12);
    auto* track_select = new QComboBox(controls);
    track_select->setMinimumWidth(240);
    for (const auto& track : snapshot.tracks) track_select->addItem(qstr(track.name), qstr(track.id));
    int selected_index = track_select->findData(qstr(selected_track_id_));
    if (selected_index < 0 && track_select->count() > 0) selected_index = 0;
    if (selected_index >= 0) track_select->setCurrentIndex(selected_index);
    controls_layout->addWidget(new QLabel(QStringLiteral("Faixa"), controls));
    controls_layout->addWidget(track_select);
    controls_layout->addStretch(1);
    outer->addWidget(controls);
    if (snapshot.tracks.empty()) {
        auto* empty = new QLabel(QStringLiteral("Adicione uma faixa no Editor para configurar o EQ e o compressor."));
        empty->setObjectName("Muted");
        empty->setAlignment(Qt::AlignCenter);
        outer->addWidget(empty, 1);
        return page;
    }

    const auto selected_id = utf8(track_select->currentData().toString());
    const auto track_it = std::find_if(snapshot.tracks.begin(), snapshot.tracks.end(),
        [&selected_id](const auto& track) { return track.id == selected_id; });
    const auto& selected = track_it != snapshot.tracks.end() ? *track_it : snapshot.tracks.front();
    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    auto* grid = new QGridLayout(content);
    grid->setContentsMargins(34, 4, 34, 24);
    grid->setSpacing(16);

    auto* eq = makeCard(QStringLiteral("Equalizador paramétrico"));
    auto* eq_layout = static_cast<QVBoxLayout*>(eq->layout());
    auto* eq_note = new QLabel(QStringLiteral("8 bandas • 20 Hz a 20 kHz • ganho de −24 a +24 dB • Q de 0,1 a 18"));
    eq_note->setObjectName("Muted");
    eq_layout->addWidget(eq_note);
    auto* eq_curve = new EqResponseCanvas(eq);
    eq_curve->setData(selected.equalizer_bands, snapshot.settings.sample_rate);
    eq_layout->addWidget(eq_curve);
    auto band_state = std::make_shared<std::array<
        projects::ProjectEqualizerBandSettings,
        projects::kProjectEqualizerBandCount>>(selected.equalizer_bands);
    auto* eq_table = new QTableWidget(8, 4, eq);
    eq_table->setHorizontalHeaderLabels({
        QStringLiteral("Ativa"), QStringLiteral("Frequência (Hz)"),
        QStringLiteral("Ganho (dB)"), QStringLiteral("Q")
    });
    eq_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    eq_table->verticalHeader()->setVisible(false);
    eq_table->setFixedHeight(8 * 38 + 36);
    for (std::size_t index = 0; index < selected.equalizer_bands.size(); ++index) {
        const auto& band = selected.equalizer_bands[index];
        auto* enabled = new QCheckBox(eq_table);
        enabled->setChecked(band.enabled);
        enabled->setTristate(false);
        eq_table->setCellWidget(static_cast<int>(index), 0, enabled);
        auto* frequency = makeNumber(20.0, 20000.0, band.frequency_hz, 1, " Hz");
        auto* gain = makeNumber(-24.0, 24.0, band.gain_db, 1, " dB");
        auto* q = makeNumber(0.1, 18.0, band.q, 2);
        eq_table->setCellWidget(static_cast<int>(index), 1, frequency);
        eq_table->setCellWidget(static_cast<int>(index), 2, gain);
        eq_table->setCellWidget(static_cast<int>(index), 3, q);
        auto commit_band = [this, id = selected.id, index, enabled, frequency,
            gain, q, eq_curve, band_state,
            sample_rate = snapshot.settings.sample_rate] {
            const audio::ParametricEqBandSettings settings{
                enabled->isChecked(),
                static_cast<float>(frequency->value()),
                static_cast<float>(gain->value()),
                static_cast<float>(q->value())
            };
            const auto changed = application_->set_track_equalizer_band(id, index, settings);
            if (!changed) {
                showFailure(QStringLiteral("Equalizador"), changed.error().message);
            } else {
                (*band_state)[index] = {
                    settings.enabled, settings.frequency_hz,
                    settings.gain_db, settings.q};
                eq_curve->setData(*band_state, sample_rate);
                saveProject();
            }
        };
        connect(enabled, &QCheckBox::toggled, this, [commit_band](bool) { commit_band(); });
        connect(frequency, &QDoubleSpinBox::editingFinished, this, commit_band);
        connect(gain, &QDoubleSpinBox::editingFinished, this, commit_band);
        connect(q, &QDoubleSpinBox::editingFinished, this, commit_band);
    }
    eq_layout->addWidget(eq_table);

    auto* compressor = makeCard(QStringLiteral("Compressor"));
    auto* comp_layout = static_cast<QVBoxLayout*>(compressor->layout());
    auto* compressor_curve = new CompressorCurveCanvas(compressor);
    compressor_curve->setSettings(selected.compressor);
    comp_layout->addWidget(compressor_curve);
    auto* enabled = new QCheckBox(QStringLiteral("Ativar compressor"), compressor);
    enabled->setChecked(selected.compressor.enabled);
    comp_layout->addWidget(enabled);
    auto* threshold = makeNumber(-60.0, 0.0, selected.compressor.threshold_db, 1, " dB");
    auto* ratio = makeNumber(1.0, 20.0, selected.compressor.ratio, 1, ":1");
    auto* attack = makeNumber(0.1, 200.0, selected.compressor.attack_ms, 1, " ms");
    auto* release = makeNumber(5.0, 2000.0, selected.compressor.release_ms, 1, " ms");
    auto* knee = makeNumber(0.0, 24.0, selected.compressor.knee_db, 1, " dB");
    auto* makeup = makeNumber(-24.0, 24.0, selected.compressor.makeup_gain_db, 1, " dB");
    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Threshold"), threshold);
    form->addRow(QStringLiteral("Ratio"), ratio);
    form->addRow(QStringLiteral("Attack"), attack);
    form->addRow(QStringLiteral("Release"), release);
    form->addRow(QStringLiteral("Knee"), knee);
    form->addRow(QStringLiteral("Makeup gain"), makeup);
    comp_layout->addLayout(form);
    auto commit_compressor = [this, id = selected.id, enabled, threshold,
        ratio, attack, release, knee, makeup, compressor_curve] {
        const audio::CompressorSettings settings{
            enabled->isChecked(),
            static_cast<float>(threshold->value()),
            static_cast<float>(ratio->value()),
            static_cast<float>(attack->value()),
            static_cast<float>(release->value()),
            static_cast<float>(knee->value()),
            static_cast<float>(makeup->value())
        };
        const auto changed = application_->set_track_compressor_settings(id, settings);
        if (!changed) {
            showFailure(QStringLiteral("Compressor"), changed.error().message);
        } else {
            compressor_curve->setSettings({
                settings.enabled, settings.threshold_db, settings.ratio,
                settings.attack_ms, settings.release_ms, settings.knee_db,
                settings.makeup_gain_db});
            saveProject();
        }
    };
    connect(enabled, &QCheckBox::toggled, this, [commit_compressor](bool) { commit_compressor(); });
    for (auto* spin : {threshold, ratio, attack, release, knee, makeup}) {
        connect(spin, &QDoubleSpinBox::editingFinished, this, commit_compressor);
    }

    grid->addWidget(eq, 0, 0, 1, 2);
    grid->addWidget(compressor, 0, 2, 1, 1);
    grid->setColumnStretch(0, 2);
    grid->setColumnStretch(1, 0);
    grid->setColumnStretch(2, 1);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    connect(track_select, qOverload<int>(&QComboBox::currentIndexChanged), this,
        [this, track_select](int index) {
        if (index < 0) return;
        selected_track_id_ = utf8(track_select->itemData(index).toString());
        refreshViews();
        navigate(Page::Effects);
    });
    return page;
}

QWidget* DesktopMainWindow::buildExportPage() {
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(makeHeading(
        QStringLiteral("Exportar áudio"),
        QStringLiteral("Renderize a sessão pelo exportador C++ do VM SOUND, sem depender do navegador.")));

    auto* content = new QWidget;
    auto* layout = new QHBoxLayout(content);
    layout->setContentsMargins(34, 6, 34, 34);
    layout->setSpacing(18);
    auto* file_card = makeCard(QStringLiteral("Arquivo de saída"));
    auto* file_layout = static_cast<QVBoxLayout*>(file_card->layout());
    auto* name = new QLineEdit(QStringLiteral("VM-SOUND-Export"));
    auto* format = new QComboBox;
    format->addItem(QStringLiteral("PCM 16 bits"), "pcm16");
    format->addItem(QStringLiteral("PCM 24 bits (padrão)"), "pcm24");
    format->addItem(QStringLiteral("PCM 32 bits"), "pcm32");
    format->addItem(QStringLiteral("Float32"), "f32");
    file_layout->addWidget(new QLabel(QStringLiteral("Nome do arquivo")));
    file_layout->addWidget(name);
    file_layout->addWidget(new QLabel(QStringLiteral("Formato")));
    file_layout->addWidget(format);
    file_layout->addWidget(new QLabel(QStringLiteral("Canais: Estéreo   •   Taxa: a do projeto")));
    auto* export_button = makeButton(QStringLiteral("Exportar WAV"), true);
    file_layout->addWidget(export_button);
    file_layout->addStretch(1);
    connect(export_button, &QPushButton::clicked, this, [this, name, format] {
        const QString suggested = name->text().trimmed().isEmpty()
            ? QStringLiteral("VM-SOUND-Export.wav")
            : name->text().trimmed() + QStringLiteral(".wav");
        const auto file = QFileDialog::getSaveFileName(
            this, QStringLiteral("Exportar áudio"), suggested,
            QStringLiteral("Áudio WAV (*.wav)"));
        if (file.isEmpty()) return;

        exporting::WavExportOptions options;
        const auto selected_format = format->currentData().toString();
        if (selected_format == "pcm16") {
            options.sample_format = exporting::WavSampleFormat::Pcm16;
        } else if (selected_format == "pcm32") {
            options.sample_format = exporting::WavSampleFormat::Pcm32;
        } else if (selected_format == "f32") {
            options.sample_format = exporting::WavSampleFormat::Float32;
        } else {
            options.sample_format = exporting::WavSampleFormat::Pcm24;
        }
        const auto exported = application_->export_project_wav(
            std::filesystem::path(file.toStdWString()), options);
        if (!exported) {
            showFailure(QStringLiteral("Exportar áudio"), exported.error().message);
            return;
        }
        saveProject();
        QMessageBox::information(this, QStringLiteral("Exportação concluída"),
            QString("Arquivo salvo em:\\n%1\\n\\n%2 quadros • %3 Hz")
                .arg(file)
                .arg(static_cast<qulonglong>(exported.value().frame_count))
                .arg(exported.value().sample_rate));
    });

    auto* report = makeCard(QStringLiteral("Detalhes da sessão"));
    auto* report_layout = static_cast<QVBoxLayout*>(report->layout());
    const auto snapshot = projectSnapshot();
    std::uint64_t frames = projectDurationFrames(snapshot);
    const double seconds = static_cast<double>(frames) / snapshot.settings.sample_rate;
    auto* stats = new QLabel(QString("%1 faixa(s)\n%2 mídia(s)\nDuração estimada: %3\nTaxa: %4 Hz")
        .arg(snapshot.tracks.size())
        .arg(snapshot.assets.size())
        .arg(fmtTime(seconds))
        .arg(snapshot.settings.sample_rate), report);
    stats->setObjectName("Muted");
    report_layout->addWidget(stats);
    report_layout->addStretch(1);
    layout->addWidget(file_card, 1);
    layout->addWidget(report, 1);
    outer->addWidget(content, 1);
    return page;
}

QWidget* DesktopMainWindow::buildEnginePage() {
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(makeHeading(
        QStringLiteral("Motor de áudio"),
        QStringLiteral("Diagnóstico da conexão com o dispositivo de saída e a entrada WASAPI.")));
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(34, 10, 34, 34);
    auto* card = makeCard(QStringLiteral("Estado atual"));
    auto* card_layout = static_cast<QVBoxLayout*>(card->layout());
    auto* state = new QLabel;
    state->setObjectName("Value");
    auto* capture = new QLabel;
    capture->setObjectName("Muted");
    auto* config = new QLabel;
    config->setObjectName("Muted");
    card_layout->addWidget(state);
    card_layout->addWidget(capture);
    card_layout->addWidget(config);
    const auto snapshot = projectSnapshot();
    state->setText(application_->audio_state() == audio::AudioEngineState::Running
        ? QStringLiteral("Motor WASAPI: em execução")
        : QStringLiteral("Motor WASAPI: parado"));
    capture->setText(capture_available_
        ? QStringLiteral("Entrada de captura detectada")
        : QStringLiteral("Nenhuma entrada de captura disponível"));
    config->setText(QString("Projeto: %1 Hz  •  2 canais de saída  •  buffer solicitado: 512 quadros")
        .arg(snapshot.settings.sample_rate));
    layout->addWidget(card);
    layout->addStretch(1);
    outer->addWidget(content, 1);
    return page;
}

void DesktopMainWindow::buildInspector() {
    if (!inspector_->layout()) {
        auto* layout = new QVBoxLayout(inspector_);
        layout->setContentsMargins(14, 16, 14, 14);
        layout->setSpacing(12);
    }
    refreshInspector();
}

void DesktopMainWindow::refreshInspector() {
    if (!inspector_ || !inspector_->layout()) return;
    auto* layout = static_cast<QVBoxLayout*>(inspector_->layout());
    while (auto* item = layout->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    auto* heading = new QLabel(QStringLiteral("PROPRIEDADES"), inspector_);
    heading->setStyleSheet("color:#a4a4ad;font-size:11px;font-weight:700;letter-spacing:1px;");
    layout->addWidget(heading);

    const auto snapshot = projectSnapshot();
    const auto track = std::find_if(snapshot.tracks.begin(), snapshot.tracks.end(),
        [this](const auto& item) { return item.id == selected_track_id_; });
    if (track != snapshot.tracks.end()) {
        auto* card = makeCard(qstr(track->name));
        auto* form = new QFormLayout;
        auto* gain = makeNumber(-90.0, 12.0, track->gain_db, 1, " dB");
        auto* pan = makeNumber(-1.0, 1.0, track->pan, 2);
        form->addRow(QStringLiteral("Ganho"), gain);
        form->addRow(QStringLiteral("Pan"), pan);
        static_cast<QVBoxLayout*>(card->layout())->addLayout(form);
        auto* toggles = new QHBoxLayout;
        auto* mute = new QCheckBox(QStringLiteral("Mute"));
        auto* solo = new QCheckBox(QStringLiteral("Solo"));
        mute->setChecked(track->muted);
        solo->setChecked(track->solo);
        toggles->addWidget(mute);
        toggles->addWidget(solo);
        static_cast<QVBoxLayout*>(card->layout())->addLayout(toggles);
        layout->addWidget(card);
        connect(gain, &QDoubleSpinBox::editingFinished, this, [this, id = track->id, gain] {
            setTrackGain(id, static_cast<float>(gain->value()));
            saveProject();
        });
        connect(pan, &QDoubleSpinBox::editingFinished, this, [this, id = track->id, pan] {
            setTrackPan(id, static_cast<float>(pan->value()));
            saveProject();
        });
        connect(mute, &QCheckBox::toggled, this, [this, id = track->id](bool value) {
            setTrackMute(id, value);
            saveProject();
        });
        connect(solo, &QCheckBox::toggled, this, [this, id = track->id](bool value) {
            setTrackSolo(id, value);
            saveProject();
        });
        auto* fx = makeButton(QStringLiteral("Abrir efeitos"));
        static_cast<QVBoxLayout*>(card->layout())->addWidget(fx);
        connect(fx, &QPushButton::clicked, this, [this] { navigate(Page::Effects); });
        const auto selected_region = std::find_if(
            track->regions.begin(), track->regions.end(),
            [this](const auto& item) { return item.id == selected_region_id_; });
        if (selected_region != track->regions.end()) {
            const auto region_copy = *selected_region;
            const auto region_asset = std::find_if(
                snapshot.assets.begin(), snapshot.assets.end(),
                [&region_copy](const auto& item) { return item.id == region_copy.asset_id; });
            const double project_rate = std::max(
                1.0, static_cast<double>(snapshot.settings.sample_rate));
            const double source_rate = region_asset != snapshot.assets.end() &&
                region_asset->source_sample_rate > 0U
                ? static_cast<double>(region_asset->source_sample_rate)
                : project_rate;
            const double source_start_seconds =
                static_cast<double>(region_copy.source_start_frame) / source_rate;
            const double available_seconds = region_asset != snapshot.assets.end()
                ? std::max(0.005, region_asset->duration_seconds - source_start_seconds)
                : 86400.0;
            const double start_seconds =
                static_cast<double>(region_copy.timeline_start_frame) / project_rate;
            const double length_seconds =
                static_cast<double>(region_copy.length_frames) / project_rate;

            auto* region_card = makeCard(QStringLiteral("Região selecionada"));
            auto* region_form = new QFormLayout;
            auto* start = makeNumber(0.0, 86400.0, start_seconds, 3, " s");
            auto* length = makeNumber(0.005, available_seconds, length_seconds, 3, " s");
            auto* region_gain = makeNumber(-90.0, 12.0, region_copy.gain_db, 1, " dB");
            auto* fade_in = makeNumber(
                0.0, length_seconds, static_cast<double>(region_copy.fade_in_frames) / project_rate, 3, " s");
            auto* fade_out = makeNumber(
                0.0, length_seconds, static_cast<double>(region_copy.fade_out_frames) / project_rate, 3, " s");
            region_form->addRow(QStringLiteral("Início na timeline"), start);
            region_form->addRow(QStringLiteral("Duração"), length);
            region_form->addRow(QStringLiteral("Ganho do clip"), region_gain);
            region_form->addRow(QStringLiteral("Fade-in"), fade_in);
            region_form->addRow(QStringLiteral("Fade-out"), fade_out);
            static_cast<QVBoxLayout*>(region_card->layout())->addLayout(region_form);

            auto* source = new QLabel(QString("Origem na mídia: %1 s")
                .arg(source_start_seconds, 0, 'f', 3), region_card);
            source->setObjectName("Muted");
            static_cast<QVBoxLayout*>(region_card->layout())->addWidget(source);
            auto* hint = new QLabel(
                QStringLiteral("Arraste o centro da região para mover e as bordas para cortar. "
                               "As alterações estruturais param e retomam o motor automaticamente."),
                region_card);
            hint->setObjectName("Muted");
            hint->setWordWrap(true);
            static_cast<QVBoxLayout*>(region_card->layout())->addWidget(hint);
            layout->addWidget(region_card);

            const auto track_id = track->id;
            const auto commit_region_controls =
                [this, track_id, region_copy, start, length, region_gain, fade_in, fade_out, project_rate] {
                    const double duration_seconds = length->value();
                    if (fade_in->value() + fade_out->value() > duration_seconds + 1.0e-6) {
                        QMessageBox::warning(
                            this, QStringLiteral("Fades da região"),
                            QStringLiteral("A soma do fade-in e do fade-out não pode ultrapassar a duração da região."));
                        return;
                    }
                    auto edited = region_copy;
                    edited.timeline_start_frame = static_cast<std::uint64_t>(
                        std::llround(start->value() * project_rate));
                    edited.length_frames = std::max<std::uint64_t>(
                        1U, static_cast<std::uint64_t>(
                            std::llround(duration_seconds * project_rate)));
                    edited.gain_db = static_cast<float>(region_gain->value());
                    edited.fade_in_frames = static_cast<std::uint64_t>(
                        std::llround(fade_in->value() * project_rate));
                    edited.fade_out_frames = static_cast<std::uint64_t>(
                        std::llround(fade_out->value() * project_rate));
                    (void)commitRegionEdit(track_id, edited);
                };
            connect(start, &QDoubleSpinBox::editingFinished, this, commit_region_controls);
            connect(length, &QDoubleSpinBox::editingFinished, this, commit_region_controls);
            connect(region_gain, &QDoubleSpinBox::editingFinished, this, commit_region_controls);
            connect(fade_in, &QDoubleSpinBox::editingFinished, this, commit_region_controls);
            connect(fade_out, &QDoubleSpinBox::editingFinished, this, commit_region_controls);
        }

        auto* media = new QLabel(QString("%1 região(ões) • %2 bandas EQ ativas • Compressor %3")
            .arg(static_cast<qulonglong>(track->regions.size()))
            .arg(std::count_if(track->equalizer_bands.begin(), track->equalizer_bands.end(),
                [](const auto& band) { return band.enabled; }))
            .arg(track->compressor.enabled ? "ligado" : "desligado"));
        media->setObjectName("Muted");
        media->setWordWrap(true);
        layout->addWidget(media);
    } else {
        auto* empty = new QLabel(QStringLiteral("Selecione uma faixa no Editor ou no Mixer para editar os parâmetros."));
        empty->setObjectName("Muted");
        empty->setWordWrap(true);
        layout->addWidget(empty);
    }

    auto* project_card = makeCard(QStringLiteral("Projeto"));
    auto* project_form = new QFormLayout;
    auto* tempo = makeNumber(20.0, 400.0, snapshot.settings.tempo_bpm, 1, " BPM");
    auto* sample_rate = new QLabel(QString("%1 Hz").arg(snapshot.settings.sample_rate));
    sample_rate->setObjectName("Value");
    project_form->addRow(QStringLiteral("Andamento"), tempo);
    project_form->addRow(QStringLiteral("Taxa"), sample_rate);
    project_form->addRow(QStringLiteral("Faixas"), new QLabel(QString::number(static_cast<qulonglong>(snapshot.tracks.size()))));
    static_cast<QVBoxLayout*>(project_card->layout())->addLayout(project_form);
    layout->addWidget(project_card);
    connect(tempo, &QDoubleSpinBox::editingFinished, this, [this, tempo] {
        const auto changed = application_->set_project_tempo(tempo->value());
        if (!changed) showFailure(QStringLiteral("Projeto"), changed.error().message);
        else saveProject();
    });
    auto* import = makeButton(QStringLiteral("Importar áudio"));
    layout->addWidget(import);
    connect(import, &QPushButton::clicked, this, [this] { importAudio(); });
    layout->addStretch(1);
}

void DesktopMainWindow::navigate(Page page) {
    if (!pages_) return;
    int stack_index = 0;
    switch (page) {
    case Page::Project: stack_index = 0; break;
    case Page::Editor:
    case Page::Mixer: stack_index = 1; break;
    case Page::Media: stack_index = 2; break;
    case Page::Effects: stack_index = 3; break;
    case Page::Export: stack_index = 4; break;
    case Page::Engine: stack_index = 5; break;
    }
    if (stack_index < 0 || stack_index >= pages_->count()) return;

    active_page_ = page;
    const bool mixer_fullscreen = page == Page::Mixer;
    if (editor_toolbar_) editor_toolbar_->setVisible(!mixer_fullscreen);
    if (timeline_scroll_) timeline_scroll_->setVisible(!mixer_fullscreen);
    if (mixer_panel_) {
        if (mixer_fullscreen) {
            mixer_panel_->setVisible(true);
            mixer_panel_->setMinimumHeight(250);
            mixer_panel_->setMaximumHeight(QWIDGETSIZE_MAX);
            mixer_panel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        } else {
            mixer_panel_->setMinimumHeight(250);
            mixer_panel_->setMaximumHeight(340);
            mixer_panel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
            mixer_panel_->setVisible(page == Page::Editor && mixer_visible_);
        }
    }
    pages_->setCurrentIndex(stack_index);
    for (int i = 0; i < 7; ++i) {
        if (nav_buttons_[i]) nav_buttons_[i]->setChecked(i == static_cast<int>(page));
    }
}

void DesktopMainWindow::refreshViews() {
    if (!pages_) return;
    const auto current = active_page_;
    const auto snapshot = projectSnapshot();
    const auto selected = std::find_if(snapshot.tracks.begin(), snapshot.tracks.end(),
        [this](const auto& item) { return item.id == selected_track_id_; });
    if (selected == snapshot.tracks.end()) {
        selected_track_id_ = snapshot.tracks.empty() ? std::string{} : snapshot.tracks.front().id;
        selected_region_id_.clear();
    } else if (!selected_region_id_.empty() &&
        std::none_of(selected->regions.begin(), selected->regions.end(),
            [this](const auto& item) { return item.id == selected_region_id_; })) {
        selected_region_id_.clear();
    }
    next_track_id_ = 0U;
    next_region_id_ = 0U;
    recording_sequence_ = 0U;
    for (const auto& track : snapshot.tracks) {
        const std::string_view track_id(track.id);
        constexpr std::string_view track_prefix = "track-";
        if (track_id.starts_with(track_prefix)) {
            try {
                next_track_id_ = std::max(
                    next_track_id_, std::stoull(std::string(track_id.substr(track_prefix.size()))));
            } catch (...) {
                // Non-numeric track identifiers are valid; ignore them for the sequence.
            }
        }
        for (const auto& region : track.regions) {
            const std::string_view region_id(region.id);
            constexpr std::string_view import_prefix = "region-import-";
            constexpr std::string_view record_prefix = "recording-";
            try {
                if (region_id.starts_with(import_prefix)) {
                    next_region_id_ = std::max(
                        next_region_id_, std::stoull(std::string(region_id.substr(import_prefix.size()))));
                } else if (region_id.starts_with(record_prefix)) {
                    recording_sequence_ = std::max(
                        recording_sequence_, std::stoull(std::string(region_id.substr(record_prefix.size()))));
                }
            } catch (...) {
                // Other region-ID schemes are allowed; generated IDs remain unique by sequence.
            }
        }
    }
    buildPages();
    buildInspector();
    requestMissingWaveforms();
    refreshTransport();
    navigate(current);
}

projects::ProjectDocument DesktopMainWindow::projectSnapshot() const {
    const auto result = application_->project_snapshot();
    if (!result) throw std::runtime_error(result.error().message);
    return result.value();
}

std::uint64_t DesktopMainWindow::projectDurationFrames(
    const projects::ProjectDocument& project) const {
    std::uint64_t duration = 0U;
    for (const auto& track : project.tracks) {
        for (const auto& region : track.regions) {
            duration = std::max(duration, region.timeline_start_frame + region.length_frames);
        }
    }
    return duration;
}

std::uint64_t DesktopMainWindow::currentPlayheadFrame() const {
    if (!application_) return playhead_frame_;
    if (application_->audio_state() != audio::AudioEngineState::Running) return playhead_frame_;
    const auto snapshot = projectSnapshot();
    std::uint64_t position = 0U;
    for (const auto& track : snapshot.tracks) {
        position = std::max(position,
            application_->track_position_frames(track.id).value_or(0U));
    }
    return position;
}

void DesktopMainWindow::setPlayheadFrame(std::uint64_t frame) {
    const auto snapshot = projectSnapshot();
    playhead_frame_ = std::min(frame, projectDurationFrames(snapshot));
    if (application_->audio_state() == audio::AudioEngineState::Running) {
        for (const auto& track : snapshot.tracks) {
            const auto duration = application_->track_duration_frames(track.id).value_or(0U);
            if (duration == 0U) continue;
            const auto result = application_->seek_track_to_frame(
                track.id, std::min(playhead_frame_, duration));
            if (!result) showFailure(QStringLiteral("Transporte"), result.error().message);
        }
    }
    refreshTransport();
    updateTimeline();
}

void DesktopMainWindow::showFailure(const QString& title, const std::string& message) const {
    QMessageBox::critical(
        const_cast<DesktopMainWindow*>(this), title,
        qstr(message));
}

bool DesktopMainWindow::stopAudioForMutation(const QString& operation) {
    if (!application_) return false;
    if (application_->is_recording()) {
        QMessageBox::warning(
            this, operation,
            QStringLiteral("Finalize a gravação atual antes de continuar."));
        return false;
    }

    const bool application_active =
        application_->state() != core::ApplicationState::Stopped;
    const bool engine_active =
        application_->audio_state() != audio::AudioEngineState::Stopped;
    if (!application_active && !engine_active) return true;

    if (application_->audio_state() == audio::AudioEngineState::Running) {
        playhead_frame_ = currentPlayheadFrame();
    }

    const auto stopped = application_->stop();
    const bool fully_stopped =
        application_->state() == core::ApplicationState::Stopped &&
        application_->audio_state() == audio::AudioEngineState::Stopped;
    if (!fully_stopped) {
        const std::string diagnostic = stopped
            ? "A aplicação ou o motor de áudio permaneceu ativo. A operação foi cancelada."
            : stopped.error().message;
        showFailure(operation, diagnostic);
        return false;
    }

    // WASAPI can report the failure that caused the stop while still completing
    // shutdown correctly. A completed shutdown is safe for project mutations;
    // retain the diagnostic for the user without blocking the import/reset.
    if (!stopped) {
        QMessageBox::warning(
            this, operation,
            qstr(stopped.error().message) +
                QStringLiteral("\n\nO motor foi encerrado com segurança. A operação poderá continuar."));
    }
    return true;
}

void DesktopMainWindow::saveProject() {
    const auto saved = application_->save_project();
    if (!saved) showFailure(QStringLiteral("Salvar projeto"), saved.error().message);
}

void DesktopMainWindow::saveProjectAs() {
    auto name = QString::fromStdWString(project_path_.stem().wstring()) + ".vmsproj";
    const auto file = QFileDialog::getSaveFileName(
        this, QStringLiteral("Salvar projeto como"), name,
        QStringLiteral("Projeto VM SOUND (*.vmsproj);;JSON (*.json)"));
    if (file.isEmpty()) return;
    auto target = std::filesystem::path(file.toStdWString());
    auto snapshot = projectSnapshot();
    auto saved = projects::ProjectStore::save(target, snapshot);
    if (!saved) {
        showFailure(QStringLiteral("Salvar projeto"), saved.error().message);
        return;
    }
    const auto replaced = application_->replace_project(target);
    if (!replaced) {
        showFailure(QStringLiteral("Salvar projeto"), replaced.error().message);
        return;
    }
    project_path_ = std::move(target);
    refreshViews();
}

void DesktopMainWindow::openAudioAsSession() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        QStringLiteral("Abrir áudio em nova sessão"),
        QString(),
        QStringLiteral(
            "Arquivos de áudio (*.wav *.aif *.aiff *.mp3 *.aac *.adts *.m4a *.mp4 *.wma *.asf *.flac *.3gp *.3gpp *.3gp2 *.3g2);;"
            "Todos os arquivos (*.*)"));
    if (files.isEmpty()) return;
    if (application_->is_recording()) {
        QMessageBox::warning(
            this, QStringLiteral("Gravação ativa"),
            QStringLiteral("Finalize a gravação antes de abrir outra sessão."));
        return;
    }

    const auto current = projectSnapshot();
    const bool has_current_content = !current.assets.empty() ||
        std::any_of(current.tracks.begin(), current.tracks.end(),
            [](const auto& track) { return !track.regions.empty(); });
    if (has_current_content) {
        const auto decision = QMessageBox::question(
            this,
            QStringLiteral("Substituir sessão atual"),
            QStringLiteral(
                "Uma nova sessão será criada para os áudios selecionados. "
                "A montagem atual será substituída, mas os arquivos de áudio originais não serão apagados.\n\n"
                "Deseja continuar?"),
            QMessageBox::Yes | QMessageBox::Cancel,
            QMessageBox::Cancel);
        if (decision != QMessageBox::Yes) return;
    }

    if (!stopAudioForMutation(QStringLiteral("Abrir áudio"))) return;

    application_->cancel_all_waveform_analyses();
    waveform_requests_.clear();
    waveform_cache_.clear();

    projects::ProjectDocument session;
    session.id = "vmsound-" + std::to_string(
        static_cast<std::uint64_t>(QDateTime::currentMSecsSinceEpoch()));
    session.settings = current.settings;
    session.master_mix = {};
    session.name = files.size() == 1
        ? utf8(QFileInfo(files.front()).completeBaseName())
        : "Sessão de áudio";

    std::vector<std::filesystem::path> audio_files;
    audio_files.reserve(static_cast<std::size_t>(files.size()));
    session.tracks.reserve(static_cast<std::size_t>(files.size()));
    for (qsizetype index = 0; index < files.size(); ++index) {
        const std::filesystem::path source(files[index].toStdWString());
        audio_files.push_back(source);

        auto track_name = utf8(QFileInfo(files[index]).completeBaseName());
        if (track_name.empty()) {
            track_name = "Faixa " + std::to_string(index + 1);
        }
        projects::TrackDefinition track;
        track.id = "track-" + std::to_string(index + 1);
        track.name = std::move(track_name);
        session.tracks.push_back(std::move(track));
    }

    const auto saved = projects::ProjectStore::save(project_path_, session);
    if (!saved) {
        showFailure(QStringLiteral("Nova sessão"), saved.error().message);
        return;
    }
    const auto replaced = application_->replace_project(project_path_);
    if (!replaced) {
        showFailure(QStringLiteral("Nova sessão"), replaced.error().message);
        return;
    }

    selected_track_id_.clear();
    selected_region_id_.clear();
    next_track_id_ = static_cast<std::uint64_t>(session.tracks.size());
    next_region_id_ = 0U;
    playhead_frame_ = 0U;
    if (!session.tracks.empty()) selected_track_id_ = session.tracks.front().id;
    refreshViews();
    navigate(Page::Media);

    for (std::size_t index = 0; index < audio_files.size(); ++index) {
        selected_track_id_ = session.tracks[index].id;
        if (!importAudioPath(audio_files[index])) {
            return;
        }
    }
    if (!session.tracks.empty()) {
        selected_track_id_ = session.tracks.front().id;
        const auto snapshot = projectSnapshot();
        if (!snapshot.tracks.empty() && !snapshot.tracks.front().regions.empty()) {
            selected_region_id_ = snapshot.tracks.front().regions.front().id;
        }
    }
    refreshViews();
    navigate(Page::Editor);
}

void DesktopMainWindow::newSession() {
    if (application_->is_recording()) {
        QMessageBox::warning(
            this, QStringLiteral("Gravação ativa"),
            QStringLiteral("Finalize a gravação antes de criar uma nova sessão."));
        return;
    }

    const auto current = projectSnapshot();
    const bool has_current_content = !current.assets.empty() ||
        std::any_of(current.tracks.begin(), current.tracks.end(),
            [](const auto& track) { return !track.regions.empty(); });
    if (has_current_content) {
        const auto decision = QMessageBox::question(
            this,
            QStringLiteral("Nova sessão"),
            QStringLiteral(
                "A sessão atual será fechada e substituída por uma sessão vazia. "
                "Os arquivos de áudio originais não serão apagados.\n\n"
                "Deseja continuar?"),
            QMessageBox::Yes | QMessageBox::Cancel,
            QMessageBox::Cancel);
        if (decision != QMessageBox::Yes) return;
    }

    if (!stopAudioForMutation(QStringLiteral("Nova sessão"))) return;

    application_->cancel_all_waveform_analyses();
    waveform_requests_.clear();
    waveform_cache_.clear();

    projects::ProjectDocument session;
    session.id = "vmsound-" + std::to_string(
        static_cast<std::uint64_t>(QDateTime::currentMSecsSinceEpoch()));
    session.name = "Sessão sem título";
    session.settings = current.settings;
    session.tracks.push_back({"track-1", "Faixa 1"});

    const auto saved = projects::ProjectStore::save(project_path_, session);
    if (!saved) {
        showFailure(QStringLiteral("Nova sessão"), saved.error().message);
        return;
    }
    const auto replaced = application_->replace_project(project_path_);
    if (!replaced) {
        showFailure(QStringLiteral("Nova sessão"), replaced.error().message);
        return;
    }

    selected_track_id_ = "track-1";
    selected_region_id_.clear();
    next_track_id_ = 1U;
    next_region_id_ = 0U;
    playhead_frame_ = 0U;
    refreshViews();
    navigate(Page::Project);
}

void DesktopMainWindow::importAudio() {
    const auto file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Adicionar áudio à sessão"), QString(),
        QStringLiteral("Áudio suportado (*.wav *.aif *.aiff *.mp3 *.aac *.adts *.m4a *.mp4 *.wma *.asf *.flac *.3gp *.3gpp *.3gp2 *.3g2);;Todos os arquivos (*.*)"));
    if (!file.isEmpty()) importAudioPath(std::filesystem::path(file.toStdWString()));
}

bool DesktopMainWindow::importAudioPath(const std::filesystem::path& source) {
    if (application_->is_recording()) {
        QMessageBox::warning(this, QStringLiteral("Gravação ativa"),
            QStringLiteral("Finalize a gravação antes de importar outra mídia."));
        return false;
    }
    const bool was_running =
        application_->state() == core::ApplicationState::Running &&
        application_->audio_state() == audio::AudioEngineState::Running;
    if (!stopAudioForMutation(QStringLiteral("Adicionar áudio"))) return false;
    const auto imported = application_->import_audio_asset(source);
    if (!imported) {
        if (was_running) (void)application_->start();
        showFailure(QStringLiteral("Adicionar áudio"), imported.error().message);
        return false;
    }
    auto snapshot = projectSnapshot();
    if (snapshot.tracks.empty()) {
        projects::TrackDefinition track;
        track.id = "track-" + std::to_string(++next_track_id_);
        track.name = utf8(QString::fromStdWString(source.stem().wstring()));
        if (track.name.empty()) track.name = "Áudio importado";
        const auto added = application_->add_track(std::move(track));
        if (!added) {
            showFailure(QStringLiteral("Adicionar áudio"), added.error().message);
            return false;
        }
        snapshot = projectSnapshot();
    }
    auto target = std::find_if(snapshot.tracks.begin(), snapshot.tracks.end(),
        [this](const auto& item) { return item.id == selected_track_id_; });
    if (target == snapshot.tracks.end()) target = snapshot.tracks.begin();

    projects::ClipRegionDefinition region;
    region.id = "region-import-" + std::to_string(next_region_id_++);
    region.asset_id = imported.value().id;
    region.timeline_start_frame = playhead_frame_;
    region.source_start_frame = 0U;
    region.length_frames = std::max<std::uint64_t>(1U,
        static_cast<std::uint64_t>(std::floor(
            imported.value().duration_seconds * snapshot.settings.sample_rate + 1.0e-9)));
    const auto added_region = application_->add_timeline_region(target->id, region);
    if (!added_region) {
        showFailure(QStringLiteral("Adicionar áudio"), added_region.error().message);
        return false;
    }
    selected_track_id_ = target->id;
    selected_region_id_ = region.id;
    const auto saved = application_->save_project();
    if (!saved) {
        showFailure(QStringLiteral("Salvar sessão"), saved.error().message);
        return false;
    }
    if (was_running) {
        const auto started = application_->start();
        if (!started) {
            showFailure(QStringLiteral("Motor de áudio"), started.error().message);
            return false;
        }
    }
    refreshViews();
    navigate(Page::Editor);
    return true;
}

void DesktopMainWindow::addTrack() {
    if (application_->is_recording()) {
        QMessageBox::warning(this, QStringLiteral("Gravação ativa"),
            QStringLiteral("Finalize a gravação antes de adicionar uma faixa."));
        return;
    }
    const bool was_running =
        application_->state() == core::ApplicationState::Running &&
        application_->audio_state() == audio::AudioEngineState::Running;
    if (!stopAudioForMutation(QStringLiteral("Adicionar faixa"))) return;
    auto snapshot = projectSnapshot();
    projects::TrackDefinition track;
    track.id = "track-" + std::to_string(++next_track_id_);
    track.name = "Faixa " + std::to_string(snapshot.tracks.size() + 1U);
    const auto added = application_->add_track(std::move(track));
    if (!added) {
        showFailure(QStringLiteral("Adicionar faixa"), added.error().message);
        return;
    }
    selected_track_id_ = "track-" + std::to_string(next_track_id_);
    saveProject();
    if (was_running) {
        const auto restarted = application_->start();
        if (!restarted) showFailure(QStringLiteral("Retomar motor de áudio"), restarted.error().message);
    }
    refreshViews();
    navigate(Page::Editor);
}

void DesktopMainWindow::selectTrack(const std::string& track_id) {
    selected_track_id_ = track_id;
    selected_region_id_.clear();
    refreshInspector();
    updateTimeline();
}

void DesktopMainWindow::selectRegion(
    const std::string& track_id, const std::string& region_id) {
    selected_track_id_ = track_id;
    selected_region_id_ = region_id;
    refreshInspector();
    updateTimeline();
}

bool DesktopMainWindow::withStoppedAudioEngine(
    const std::function<bool()>& edit) {
    if (!application_ || !edit) return false;
    if (application_->is_recording()) {
        QMessageBox::warning(
            this, QStringLiteral("Gravação ativa"),
            QStringLiteral("Finalize a gravação antes de editar uma região."));
        return false;
    }

    struct ResumeTrack final {
        std::string id;
        std::uint64_t position{0U};
        audio::TimelinePlaybackState state{audio::TimelinePlaybackState::Stopped};
    };

    const auto snapshot = projectSnapshot();
    const bool engine_was_running =
        application_->state() == core::ApplicationState::Running &&
        application_->audio_state() == audio::AudioEngineState::Running;
    const bool lifecycle_active =
        application_->state() != core::ApplicationState::Stopped ||
        application_->audio_state() != audio::AudioEngineState::Stopped;
    const auto previous_playhead = currentPlayheadFrame();
    std::vector<ResumeTrack> resume_tracks;

    const auto restore_transport = [this, &resume_tracks, previous_playhead]() {
        bool restored = true;
        if (application_->audio_state() != audio::AudioEngineState::Running) {
            const auto started = application_->start();
            if (!started) {
                showFailure(
                    QStringLiteral("Retomar motor de áudio"),
                    started.error().message);
                playhead_frame_ = previous_playhead;
                refreshViews();
                return false;
            }
        }

        if (application_->audio_state() != audio::AudioEngineState::Running) {
            showFailure(
                QStringLiteral("Retomar reprodução"),
                QStringLiteral("O motor de áudio não voltou ao estado de execução.").toStdString());
            playhead_frame_ = previous_playhead;
            refreshViews();
            return false;
        }

        for (const auto& track : resume_tracks) {
            if (track.state != audio::TimelinePlaybackState::Playing &&
                track.state != audio::TimelinePlaybackState::Paused) {
                continue;
            }

            const auto duration =
                application_->track_duration_frames(track.id).value_or(0U);
            if (duration == 0U || track.position >= duration) continue;

            const auto seek = application_->seek_track_to_frame(
                track.id, std::min(track.position, duration));
            if (!seek) {
                showFailure(
                    QStringLiteral("Retomar reprodução"), seek.error().message);
                restored = false;
                continue;
            }

            const auto playing = application_->play_track(track.id);
            if (!playing) {
                showFailure(
                    QStringLiteral("Retomar reprodução"), playing.error().message);
                restored = false;
                continue;
            }

            if (track.state == audio::TimelinePlaybackState::Paused) {
                const auto paused = application_->pause_track(track.id);
                if (!paused) {
                    showFailure(
                        QStringLiteral("Restaurar pausa"), paused.error().message);
                    restored = false;
                }
            }
        }

        playhead_frame_ = previous_playhead;
        refreshViews();
        return restored;
    };

    if (engine_was_running) {
        resume_tracks.reserve(snapshot.tracks.size());
        for (const auto& track : snapshot.tracks) {
            resume_tracks.push_back({
                track.id,
                application_->track_position_frames(track.id).value_or(0U),
                application_->track_playback_state(track.id).value_or(
                    audio::TimelinePlaybackState::Stopped)
            });

            const auto stopped_track = application_->stop_track(track.id);
            if (!stopped_track) {
                showFailure(
                    QStringLiteral("Editar região"), stopped_track.error().message);
                // Some earlier tracks may already have been stopped. Restore
                // every captured state before returning from this partial stop.
                (void)restore_transport();
                return false;
            }
        }

        if (!stopAudioForMutation(QStringLiteral("Editar região"))) {
            // If the old engine is still usable after a failed stop, restore
            // the per-track transport state captured above.
            if (application_->audio_state() == audio::AudioEngineState::Running) {
                (void)restore_transport();
            }
            return false;
        }
    } else if (lifecycle_active) {
        // A failed WASAPI endpoint can leave the outer application active while
        // no longer reporting AudioEngineState::Running. Reconcile both layers
        // before calling a project mutation that requires Stopped.
        if (!stopAudioForMutation(QStringLiteral("Editar região"))) return false;
    }

    bool edited = false;
    try {
        edited = edit();
    } catch (const std::exception& exception) {
        showFailure(QStringLiteral("Editar região"), exception.what());
    } catch (...) {
        showFailure(QStringLiteral("Editar região"),
            "Ocorreu um erro inesperado ao editar a região.");
    }

    if (engine_was_running) {
        (void)restore_transport();
    } else {
        playhead_frame_ = previous_playhead;
        refreshViews();
    }
    return edited;
}

bool DesktopMainWindow::commitRegionEdit(
    const std::string& track_id,
    const projects::ClipRegionDefinition& edited_region) {
    const auto previous = application_->track_region(track_id, edited_region.id);
    if (!previous.has_value()) {
        QMessageBox::warning(
            this, QStringLiteral("Editar região"),
            QStringLiteral("A região selecionada não existe mais no projeto."));
        return false;
    }

    if (edited_region.length_frames == 0U ||
        edited_region.timeline_start_frame > projects::kMaximumProjectTimelineFrame ||
        edited_region.length_frames >
            projects::kMaximumProjectTimelineFrame - edited_region.timeline_start_frame ||
        edited_region.fade_in_frames > edited_region.length_frames ||
        edited_region.fade_out_frames >
            edited_region.length_frames - edited_region.fade_in_frames ||
        !std::isfinite(edited_region.gain_db) ||
        edited_region.gain_db < -90.0F || edited_region.gain_db > 12.0F) {
        QMessageBox::warning(
            this, QStringLiteral("Editar região"),
            QStringLiteral("Os valores da região estão fora dos limites permitidos."));
        refreshInspector();
        updateTimeline();
        return false;
    }

    return withStoppedAudioEngine([this, track_id, previous = *previous, edited_region] {
        const auto structure = application_->update_timeline_region(
            track_id, edited_region.id,
            edited_region.timeline_start_frame,
            edited_region.source_start_frame,
            edited_region.length_frames);
        if (!structure) {
            showFailure(QStringLiteral("Editar região"), structure.error().message);
            return false;
        }

        const auto processing = application_->set_timeline_region_processing(
            track_id, edited_region.id, edited_region.gain_db,
            edited_region.fade_in_frames, edited_region.fade_out_frames);
        if (!processing) {
            const auto rollback_structure = application_->update_timeline_region(
                track_id, previous.id,
                previous.timeline_start_frame,
                previous.source_start_frame,
                previous.length_frames);
            if (rollback_structure) {
                (void)application_->set_timeline_region_processing(
                    track_id, previous.id, previous.gain_db,
                    previous.fade_in_frames, previous.fade_out_frames);
            }
            showFailure(QStringLiteral("Processamento da região"), processing.error().message);
            return false;
        }

        const auto saved = application_->save_project();
        if (!saved) {
            const auto rollback_structure = application_->update_timeline_region(
                track_id, previous.id,
                previous.timeline_start_frame,
                previous.source_start_frame,
                previous.length_frames);
            if (rollback_structure) {
                (void)application_->set_timeline_region_processing(
                    track_id, previous.id, previous.gain_db,
                    previous.fade_in_frames, previous.fade_out_frames);
            }
            showFailure(QStringLiteral("Salvar região"), saved.error().message);
            return false;
        }
        return true;
    });
}

void DesktopMainWindow::startOrPausePlayback() {
    const auto snapshot = projectSnapshot();
    const bool running = application_->audio_state() == audio::AudioEngineState::Running;
    bool any_playing = false;
    for (const auto& track : snapshot.tracks) {
        if (application_->track_playback_state(track.id) ==
            audio::TimelinePlaybackState::Playing) {
            any_playing = true;
            break;
        }
    }
    if (running && any_playing) {
        for (const auto& track : snapshot.tracks) {
            if (application_->track_playback_state(track.id) ==
                audio::TimelinePlaybackState::Playing) {
                const auto paused = application_->pause_track(track.id);
                if (!paused) showFailure(QStringLiteral("Pausar"), paused.error().message);
            }
        }
        playhead_frame_ = currentPlayheadFrame();
        refreshTransport();
        return;
    }
    startPlayback();
}

void DesktopMainWindow::startPlayback() {
    const auto snapshot = projectSnapshot();
    if (projectDurationFrames(snapshot) == 0U) {
        QMessageBox::information(this, QStringLiteral("Reprodução"),
            QStringLiteral("Importe um arquivo de áudio antes de iniciar a reprodução."));
        return;
    }
    if (application_->audio_state() != audio::AudioEngineState::Running) {
        const auto started = application_->start();
        if (!started) {
            showFailure(QStringLiteral("Motor de áudio"), started.error().message);
            return;
        }
    }
    bool started_track = false;
    for (const auto& track : snapshot.tracks) {
        const auto duration = application_->track_duration_frames(track.id).value_or(0U);
        if (duration == 0U || playhead_frame_ >= duration) continue;
        const auto seek = application_->seek_track_to_frame(
            track.id, std::min(playhead_frame_, duration));
        if (!seek) {
            showFailure(QStringLiteral("Posição"), seek.error().message);
            continue;
        }
        const auto result = application_->play_track(track.id);
        if (result) started_track = true;
        else if (result.error().code != core::ErrorCode::InvalidState) {
            showFailure(QStringLiteral("Reprodução"), result.error().message);
            return;
        }
    }
    if (!started_track) {
        QMessageBox::information(this, QStringLiteral("Reprodução"),
            QStringLiteral("Não há áudio depois da posição atual."));
    }
    refreshTransport();
}

void DesktopMainWindow::stopPlayback() {
    const auto snapshot = projectSnapshot();
    for (const auto& track : snapshot.tracks) (void)application_->stop_track(track.id);
    if (application_->audio_state() == audio::AudioEngineState::Running) {
        const auto stopped = application_->stop();
        if (!stopped) showFailure(QStringLiteral("Parar"), stopped.error().message);
    }
    playhead_frame_ = 0U;
    refreshTransport();
    updateTimeline();
}

void DesktopMainWindow::startRecording() {
    if (!capture_available_) {
        QMessageBox::warning(this, QStringLiteral("Gravação"),
            QStringLiteral("Nenhuma entrada WASAPI foi detectada. Conecte um microfone ou interface de áudio e reinicie o VM SOUND."));
        return;
    }
    if (application_->is_recording()) return;
    auto snapshot = projectSnapshot();
    if (snapshot.tracks.empty()) {
        addTrack();
        snapshot = projectSnapshot();
    }
    if (selected_track_id_.empty()) selected_track_id_ = snapshot.tracks.front().id;
    const auto found = std::find_if(snapshot.tracks.begin(), snapshot.tracks.end(),
        [this](const auto& track) { return track.id == selected_track_id_; });
    if (found == snapshot.tracks.end()) selected_track_id_ = snapshot.tracks.front().id;
    recording_track_id_ = selected_track_id_;
    recording_start_frame_ = currentPlayheadFrame();

    if (application_->audio_state() != audio::AudioEngineState::Running) {
        const auto started = application_->start();
        if (!started) {
            showFailure(QStringLiteral("Motor de áudio"), started.error().message);
            return;
        }
    }
    const auto monitor = application_->set_track_input_monitor(recording_track_id_, true, 0U, 0U);
    if (!monitor) {
        showFailure(QStringLiteral("Monitoramento"), monitor.error().message);
        return;
    }

    auto base = project_path_.parent_path().parent_path() / "Recordings";
    std::error_code error;
    std::filesystem::create_directories(base, error);
    if (error) {
        (void)application_->set_track_input_monitor(recording_track_id_, false);
        showFailure(QStringLiteral("Gravação"), error.message());
        return;
    }
    const auto tick = static_cast<std::uint64_t>(QDateTime::currentMSecsSinceEpoch());
    recording_path_ = base / ("Take-" + std::to_string(tick) + ".wav");
    const auto recording = application_->start_audio_recording(recording_path_);
    if (!recording) {
        (void)application_->set_track_input_monitor(recording_track_id_, false);
        showFailure(QStringLiteral("Gravação"), recording.error().message);
        return;
    }
    record_button_->setText(QStringLiteral("■"));
    record_button_->setStyleSheet("color:#ff4d5e;font-size:16px;font-weight:700;");
    refreshTransport();
}

void DesktopMainWindow::stopRecording() {
    if (!application_->is_recording()) return;
    const std::string region_id = "recording-" + std::to_string(++recording_sequence_);
    const auto stopped = application_->stop_audio_recording_to_track(
        recording_track_id_, region_id, recording_start_frame_);
    (void)application_->set_track_input_monitor(recording_track_id_, false);
    if (!stopped) {
        showFailure(QStringLiteral("Finalizar gravação"), stopped.error().message);
    } else {
        const auto saved = application_->save_project();
        if (!saved) showFailure(QStringLiteral("Salvar gravação"), saved.error().message);
        const auto region = application_->track_region(recording_track_id_, region_id);
        if (region) {
            selected_region_id_ = region_id;
            playhead_frame_ = region->timeline_start_frame + region->length_frames;
        }
    }
    recording_path_.clear();
    recording_track_id_.clear();
    record_button_->setText(QStringLiteral("●"));
    record_button_->setStyleSheet("color:#ff4d5e;font-size:19px;font-weight:700;");
    refreshViews();
}

void DesktopMainWindow::exportWav() {
    const auto file = QFileDialog::getSaveFileName(
        this, QStringLiteral("Exportar WAV"), QStringLiteral("VM-SOUND-Export.wav"),
        QStringLiteral("WAV (*.wav)"));
    if (file.isEmpty()) return;
    exporting::WavExportOptions options;
    const auto exported = application_->export_project_wav(
        std::filesystem::path(file.toStdWString()), options);
    if (!exported) {
        showFailure(QStringLiteral("Exportar WAV"), exported.error().message);
        return;
    }
    QMessageBox::information(this, QStringLiteral("Exportação concluída"),
        QString("Arquivo salvo em:\n%1\n\n%2 quadros • %3 Hz")
            .arg(file)
            .arg(exported.value().frame_count)
            .arg(exported.value().sample_rate));
}

void DesktopMainWindow::setTrackGain(const std::string& track_id, float value) {
    const auto result = application_->set_track_gain_db(track_id, value);
    if (!result) showFailure(QStringLiteral("Ganho"), result.error().message);
}

void DesktopMainWindow::setTrackPan(const std::string& track_id, float value) {
    const auto result = application_->set_track_pan(track_id, value);
    if (!result) showFailure(QStringLiteral("Pan"), result.error().message);
}

void DesktopMainWindow::setTrackMute(const std::string& track_id, bool value) {
    const auto result = application_->set_track_muted(track_id, value);
    if (!result) showFailure(QStringLiteral("Mute"), result.error().message);
}

void DesktopMainWindow::setTrackSolo(const std::string& track_id, bool value) {
    const auto result = application_->set_track_solo(track_id, value);
    if (!result) showFailure(QStringLiteral("Solo"), result.error().message);
}

void DesktopMainWindow::setMasterGain(float value) {
    const auto result = application_->set_master_gain_db(value);
    if (!result) showFailure(QStringLiteral("Ganho master"), result.error().message);
}

void DesktopMainWindow::setMasterPan(float value) {
    const auto result = application_->set_master_pan(value);
    if (!result) showFailure(QStringLiteral("Pan master"), result.error().message);
}

void DesktopMainWindow::setMasterMute(bool value) {
    const auto result = application_->set_master_muted(value);
    if (!result) showFailure(QStringLiteral("Mute master"), result.error().message);
}

void DesktopMainWindow::updateTimeline() {
    if (!timeline_ || !pages_ || timeline_->isDraggingRegion()) return;
    const auto snapshot = projectSnapshot();
    timeline_->setProject(
        snapshot, selected_track_id_, selected_region_id_,
        currentPlayheadFrame(), waveform_cache_);
}

void DesktopMainWindow::requestMissingWaveforms() {
    if (!application_) return;
    const auto snapshot = projectSnapshot();
    for (const auto& track : snapshot.tracks) {
        for (const auto& region : track.regions) {
            const auto& asset_id = region.asset_id;
            if (asset_id.empty() || waveform_cache_.contains(asset_id) ||
                waveform_requests_.contains(asset_id)) {
                continue;
            }
            waveform_requests_.insert(asset_id);
            const auto requested = application_->request_waveform_analysis(asset_id);
            if (!requested) {
                waveform_requests_.erase(asset_id);
            }
        }
    }
}

void DesktopMainWindow::collectWaveformResults() {
    if (!application_) return;
    bool changed = false;
    while (auto completion = application_->try_take_waveform_analysis()) {
        if (completion->state == audio::WaveformAnalysisJobState::Completed &&
            completion->waveform.has_value() && !completion->asset_id.empty()) {
            waveform_cache_.insert_or_assign(
                completion->asset_id, std::move(*completion->waveform));
            changed = true;
        } else if (!completion->asset_id.empty()) {
            waveform_requests_.erase(completion->asset_id);
        }
    }
    if (changed) {
        if (timeline_) timeline_->update();
        refreshProjectOverviewRibbon();
    }
}

void DesktopMainWindow::refreshProjectOverviewRibbon() {
    if (overview_ribbon_ == nullptr) return;

    const auto snapshot = projectSnapshot();
    std::size_t max_peak_count = 0U;
    for (const auto& asset : snapshot.assets) {
        const auto found = waveform_cache_.find(asset.id);
        if (found == waveform_cache_.end() || found->second.levels.empty()) continue;
        const auto& level = found->second.levels.front();
        if (level.channel_count == 0U) continue;
        const auto available = level.peaks.size() /
            static_cast<std::size_t>(level.channel_count);
        max_peak_count = std::max(max_peak_count,
            std::min(available, static_cast<std::size_t>(level.peak_count)));
    }

    if (max_peak_count == 0U) {
        overview_ribbon_->setPeaks({});
        return;
    }

    constexpr std::size_t maximum_overview_columns = 4096U;
    const std::size_t output_count =
        std::min(max_peak_count, maximum_overview_columns);
    std::vector<float> combined(output_count, 0.0F);

    for (const auto& asset : snapshot.assets) {
        const auto found = waveform_cache_.find(asset.id);
        if (found == waveform_cache_.end() || found->second.levels.empty()) continue;
        const auto& level = found->second.levels.front();
        if (level.channel_count == 0U) continue;

        const auto channels = static_cast<std::size_t>(level.channel_count);
        const auto source_count = std::min(
            level.peaks.size() / channels,
            static_cast<std::size_t>(level.peak_count));
        if (source_count == 0U) continue;

        for (std::size_t column = 0; column < output_count; ++column) {
            const auto source_index = std::min(
                source_count - 1U,
                (column * source_count) / output_count);
            float peak = 0.0F;
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const auto& envelope =
                    level.peaks[source_index * channels + channel];
                peak = std::max(peak, std::abs(envelope.minimum));
                peak = std::max(peak, std::abs(envelope.maximum));
            }
            combined[column] = std::max(combined[column],
                std::clamp(peak, 0.0F, 1.0F));
        }
    }

    overview_ribbon_->setPeaks(std::move(combined));
}

void DesktopMainWindow::refreshTransport() {
    if (!application_ || !transport_clock_) return;
    const auto snapshot = projectSnapshot();
    const auto position = currentPlayheadFrame();
    const auto duration = projectDurationFrames(snapshot);
    const double sample_rate = std::max(1.0, static_cast<double>(snapshot.settings.sample_rate));
    if (transport_progress_ != nullptr) {
        const double fraction = duration > 0U
            ? std::clamp(static_cast<double>(position) /
                static_cast<double>(duration), 0.0, 1.0)
            : 0.0;
        transport_progress_->setValue(static_cast<int>(
            std::lround(fraction * 1000.0)));
    }
    if (overview_ribbon_ != nullptr) {
        const float fraction = duration > 0U
            ? static_cast<float>(std::clamp(
                static_cast<double>(position) / static_cast<double>(duration),
                0.0, 1.0))
            : 0.0F;
        overview_ribbon_->setPlayheadFraction(fraction);
    }
    transport_clock_->setText(
        fmtTime(static_cast<double>(position) / sample_rate));
    if (transport_total_) {
        transport_total_->setText(
            "/ " + fmtTime(static_cast<double>(duration) / sample_rate));
    }
    bool playing = false;
    for (const auto& track : snapshot.tracks) {
        if (application_->track_playback_state(track.id) ==
            audio::TimelinePlaybackState::Playing) {
            playing = true;
            break;
        }
    }
    if (project_title_) project_title_->setText(qstr(snapshot.name));
    const QString state = application_->is_recording() ? QStringLiteral("Gravando")
        : playing ? QStringLiteral("Reproduzindo")
        : application_->audio_state() == audio::AudioEngineState::Running
            ? QStringLiteral("Pausado")
            : QStringLiteral("Parado");
    transport_state_->setText(QString("%1 BPM   •   %2 kHz   •   %3")
        .arg(snapshot.settings.tempo_bpm, 0, 'f', 0)
        .arg(snapshot.settings.sample_rate / 1000.0, 0, 'f', 1)
        .arg(state));
    play_button_->setText(playing ? QStringLiteral("Ⅱ") : QStringLiteral("▶"));
    record_button_->setText(application_->is_recording() ? QStringLiteral("■") : QStringLiteral("●"));
    record_button_->setEnabled(capture_available_ || application_->is_recording());

    for (const auto& track : snapshot.tracks) {
        const auto meters = track_meters_.find(track.id);
        if (meters == track_meters_.end()) continue;
        const float track_peak = application_->track_peak_level(track.id).value_or(0.0F);
        meters->second[0]->setLevel(track_peak);
        meters->second[1]->setLevel(track_peak);
    }

    const float peak = application_->master_peak_level().value_or(0.0F);
    const float rms = application_->master_rms_level().value_or(0.0F);
    const auto peak_db = linearToDb(peak);
    const auto rms_db = linearToDb(rms);
    master_left_->setValue(static_cast<int>(std::clamp((peak_db + 60.0F) / 60.0F, 0.0F, 1.0F) * 1000.0F));
    master_right_->setValue(master_left_->value());
    output_peak_->setText(QString("Pico %1\nRMS %2").arg(dbText(peak_db), dbText(rms_db)));
}

void DesktopMainWindow::closeSafely() {
    if (closing_) return;
    if (application_->is_recording()) {
        const auto decision = QMessageBox::question(this,
            QStringLiteral("Gravação em andamento"),
            QStringLiteral("Existe uma gravação em andamento. Deseja finalizá-la e salvar o take antes de fechar?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (decision != QMessageBox::Yes) return;
        stopRecording();
        if (application_->is_recording()) return;
    }
    const auto saved = application_->save_project();
    if (!saved) {
        showFailure(QStringLiteral("Fechar VM SOUND"), saved.error().message);
        return;
    }
    const auto stopped = application_->stop();
    if (!stopped) {
        showFailure(QStringLiteral("Fechar VM SOUND"), stopped.error().message);
        return;
    }
    closing_ = true;
    close();
}

void DesktopMainWindow::closeEvent(QCloseEvent* event) {
    if (closing_) {
        event->accept();
        return;
    }
    event->ignore();
    closeSafely();
}

} // namespace vmsound::ui
