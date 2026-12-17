#pragma once

#include <QWidget>

#include <vector>

namespace vmsound::ui {

class ProjectOverviewRibbon final : public QWidget {
public:
    explicit ProjectOverviewRibbon(QWidget* parent = nullptr);

    void setPeaks(std::vector<float> peaks);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<float> peaks_;
};

} // namespace vmsound::ui
