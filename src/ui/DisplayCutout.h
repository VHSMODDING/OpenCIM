// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui/Controls.h"

namespace ocim::ui {

/// Obscured part of the top edge, in the interface's coordinates.
struct DisplayCutout {
    double left = 0, right = 0, height = 0;
};

/// Moves whole HUD groups so their drawing and hit rectangles stay together.
class CutoutLayout {
public:
    void apply(const std::shared_ptr<script::Object>& main, int width, DisplayCutout cutout);

private:
    struct Moved {
        std::weak_ptr<Control> control;
        double x, y, placedX, placedY;
        double width, height, placedWidth, placedHeight;
    };
    std::vector<Moved> moved_;
    std::shared_ptr<Control> rightBackground_;
    std::weak_ptr<Control> transparentContent_;
    bool originalClickThroughSelf_ = false;
    void place(const std::shared_ptr<Control>& control, double x, double y);
    void reshape(const std::shared_ptr<Control>& control, double x, double y, double width, double height);
};

} // namespace ocim::ui
