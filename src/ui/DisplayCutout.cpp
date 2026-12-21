// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DisplayCutout.h"
#include <algorithm>
#include <limits>

namespace ocim::ui {
namespace {
std::shared_ptr<script::Object> member(const std::shared_ptr<script::Object>& object, const char* name) {
    if (!object || object->destroyed) return nullptr;
    const auto it = object->variables.find(name);
    return it == object->variables.end() ? nullptr : it->second.object();
}
std::shared_ptr<Control> control(const std::shared_ptr<script::Object>& object, const char* name) {
    return std::dynamic_pointer_cast<Control>(member(object, name));
}
} // namespace

void CutoutLayout::place(const std::shared_ptr<Control>& c, double x, double y) {
    if (c) reshape(c, x, y, c->width, c->height);
}

void CutoutLayout::reshape(const std::shared_ptr<Control>& c, double x, double y, double width, double height) {
    if (!c || c->destroyed || (c->left == x && c->top == y && c->width == width && c->height == height)) return;
    moved_.push_back({c, c->left, c->top, x, y, c->width, c->height, width, height});
    c->left = x;
    c->top = y;
    c->width = width;
    c->height = height;
}

void CutoutLayout::apply(const std::shared_ptr<script::Object>& main, int width, DisplayCutout cutout) {
    for (auto it = moved_.rbegin(); it != moved_.rend(); ++it) {
        const auto& m = *it;
        if (const auto c = m.control.lock(); c && !c->destroyed) {
            if (c->left == m.placedX) c->left = m.x;
            if (c->top == m.placedY) c->top = m.y;
            if (c->width == m.placedWidth) c->width = m.width;
            if (c->height == m.placedHeight) c->height = m.height;
        }
    }
    moved_.clear();
    if (rightBackground_) rightBackground_->visible = false;
    if (const auto c = transparentContent_.lock()) c->clickThroughSelf = originalClickThroughSelf_;
    transparentContent_.reset();
    if (cutout.height <= 0 || cutout.right <= cutout.left || width <= 0) return;
    constexpr double gap = 8, padding = 8;
    const auto money = member(main, "moneybar"), tools = member(main, "toolbar");
    const auto moneyBg = control(money, "bg"), toolbar = control(tools, "toolbar"), content = control(tools, "content");
    if (moneyBg && moneyBg->screenLeft() + moneyBg->width > cutout.left - gap) {
        const double x = std::max(0.0, cutout.left - gap - moneyBg->width);
        place(moneyBg, x, moneyBg->top);
        if (const auto groups = control(money, "groupsBg")) {
            if (const auto reputation = control(money, "reputationArea")) place(groups, reputation->screenLeft(), groups->top);
        }
    }
    if (!toolbar || !content) return;
    double rightEdge = width - gap;
    if (const auto panel = control(member(main, "linepanel"), "linepanel"); panel && panel->visible)
        rightEdge = std::min(rightEdge, panel->screenLeft() - gap);
    const auto levels = control(tools, "levelbar");
    const double extra = levels && levels->visible ? levels->width + 2 : 0;
    const double leftMin = moneyBg ? moneyBg->screenLeft() + moneyBg->width + gap + padding : gap + padding;
    const double leftMax = cutout.left - gap - padding;
    const double rightMin = cutout.right + gap + padding, rightMax = rightEdge - extra - padding;
    std::vector<std::shared_ptr<Control>> buttons;
    for (const auto& child : content->children)
        if (const auto b = std::dynamic_pointer_cast<Control>(child); b && !b->destroyed) buttons.push_back(b);
    std::stable_sort(buttons.begin(), buttons.end(), [](const auto& a, const auto& b) { return a->left < b->left; });
    if (buttons.empty()) return;
    const int count = static_cast<int>(buttons.size());
    int split = -1;
    double buttonWidth = 44, spacing = 12, leftX = 0, rightX = 0;
    // Preserve the original order, icon size and one-row height. Choose the
    // split requiring the least movement from the original button positions.
    // Only unusually narrow modes need tighter spacing or smaller icons.
    for (double size = 44; size >= 24 && split < 0; size -= 4) {
        for (double space = 12; space >= 2 && split < 0; space -= 2) {
            double best = std::numeric_limits<double>::max();
            for (int k = 0; k <= count; ++k) {
                const double lw = k ? k * size + (k - 1) * space : 0;
                const int r = count - k;
                const double rw = r ? r * size + (r - 1) * space : 0;
                if ((k && lw > leftMax - leftMin) || (r && rw > rightMax - rightMin)) continue;
                const double lx = k ? std::clamp(buttons.front()->screenLeft(), leftMin, leftMax - lw) : 0;
                const double rx = r ? std::clamp(buttons[static_cast<std::size_t>(k)]->screenLeft(), rightMin, rightMax - rw) : 0;
                double cost = 0;
                for (int i = 0; i < count; ++i) {
                    const double x = i < k ? lx + i * (size + space) : rx + (i - k) * (size + space);
                    const double delta = x - buttons[static_cast<std::size_t>(i)]->screenLeft();
                    cost += delta * delta;
                }
                if (cost < best) { best = cost; split = k; buttonWidth = size; spacing = space; leftX = lx; rightX = rx; }
            }
        }
    }
    if (split < 0) return;
    const double origin = content->screenLeft();
    for (int i = 0; i < count; ++i) {
        const auto& b = buttons[static_cast<std::size_t>(i)];
        const double x = i < split ? leftX + i * (buttonWidth + spacing) : rightX + (i - split) * (buttonWidth + spacing);
        reshape(b, x - origin, b->top, buttonWidth, b->height);
    }
    transparentContent_ = content;
    originalClickThroughSelf_ = content->clickThroughSelf;
    content->clickThroughSelf = true;
    const auto bg = control(tools, "background");
    const double first = buttons.front()->screenLeft(), last = buttons.back()->screenLeft() + buttonWidth;
    if (bg) {
        const double root = toolbar->screenLeft();
        const double leftEnd = split ? buttons[static_cast<std::size_t>(split - 1)]->screenLeft() + buttonWidth : last;
        reshape(bg, first - root - padding, bg->top, leftEnd - first + padding * 2, bg->height);
        if (split > 0 && split < count) {
            if (!rightBackground_ || rightBackground_->destroyed || rightBackground_->parent() != bg->parent()) {
                if (rightBackground_ && !rightBackground_->destroyed) rightBackground_->destroy();
                rightBackground_ = std::make_shared<Control>(bg->engine);
                rightBackground_->canActivate = false;
                rightBackground_->clickThrough = true;
                rightBackground_->attach(bg->parent());
                auto& siblings = bg->parent()->children;
                const auto at = std::find(siblings.begin(), siblings.end(), bg);
                std::rotate(at + 1, siblings.end() - 1, siblings.end());
            }
            rightBackground_->image = bg->image;
            rightBackground_->imageRef = bg->imageRef;
            rightBackground_->background = bg->background;
            rightBackground_->cropLeft = bg->cropLeft;
            rightBackground_->cropTop = bg->cropTop;
            rightBackground_->cropWidth = bg->cropWidth;
            rightBackground_->cropHeight = bg->cropHeight;
            rightBackground_->setRect(rightX - root - padding, bg->top, last - rightX + padding * 2, bg->height);
            rightBackground_->visible = true;
        }
        if (const auto left = control(tools, "left")) reshape(left, first - root - padding, left->top, padding, left->height);
        if (const auto right = control(tools, "right")) reshape(right, last - root, right->top, padding, right->height);
    }
    if (levels) place(levels, split == count ? cutout.right + gap : last + padding + 2, levels->top);
    for (const char* name : {"sizebar", "areabar"})
        if (const auto bar = control(tools, name)) place(bar, first, toolbar->top + toolbar->height + gap);
    const auto submenu = member(tools, "subMenu");
    if (const auto popup = control(submenu, "bg")) {
        const auto button = control(submenu, "button");
        const double x = button ? button->screenLeft() + (button->width - popup->width) * 0.5 : first;
        place(popup, std::clamp(x, gap, std::max(gap, rightEdge - popup->width - gap)),
              std::max(cutout.height + gap + 2, toolbar->top + toolbar->height + gap + 9));
        if (const auto close = control(submenu, "closeButton")) place(close, popup->left + popup->width - 23, popup->top - 9);
        if (button) {
            if (const auto bridge = control(tools, "backgroundExtra"))
                place(bridge, button->screenLeft() - toolbar->screenLeft() + (button->width - bridge->width) * 0.5,
                      std::max(bridge->top, cutout.height + gap));
        }
    }
}
} // namespace ocim::ui
