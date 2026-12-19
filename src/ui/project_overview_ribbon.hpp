#pragma once

#include <QWidget>

#include <vector>

namespace vmsound::ui {

class ProjectOverviewRibbon final : public QWidget {
public:
    explicit ProjectOverviewRibbon(QWidget* parent = nullptr);

    void setPeaks(std::vector<float> peaks);
    void setPlayheadFraction(float fraction);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<float> peaks_;
    float playhead_fraction_{0.0F};
};

} // namespace vmsound::ui
