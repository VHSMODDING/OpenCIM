// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Controls.h"

#include "script/Interpreter.h"

#include "ui/Text.h"

#include <algorithm>
#include <cmath>

namespace ocim::ui {

Value GraphControl::get(script::Interpreter& in, const std::string& name) {
    if (name == "segmentCount") return Value(segments_);
    if (name == "viewOffset") return Value(offset_);
    if (name == "minValue") return Value(static_cast<double>(min_));
    if (name == "maxValue") return Value(static_cast<double>(max_));
    if (name == "textFormat") return Value(format_);
    if (name == "verticalLines") return Value(vertical_);
    if (name == "horizontalLines") return Value(horizontal_);
    if (name == "automaticUpdate") {
        const auto it = props.find(name);
        return it == props.end() ? Value(true) : it->second;
    }
    return Control::get(in, name);
}

void GraphControl::set(script::Interpreter& in, const std::string& name, const Value& v) {
    if (name == "segmentCount") {
        segments_ = std::clamp<std::int64_t>(v.toInt(), 2, 65536);
        offset_ = std::min(offset_, segments_ - 2);
        for (Curve& c : curves_) c.values.clear();
        head_ = 0;
    } else if (name == "viewOffset") {
        offset_ = std::max<std::int64_t>(0, std::min(v.toInt(), segments_ - 2)); // two points at least
    } else if (name == "minValue") {
        min_ = static_cast<float>(v.toFloat());
    } else if (name == "maxValue") {
        max_ = static_cast<float>(v.toFloat());
    } else if (name == "textFormat") {
        format_ = v.toString();
    } else if (name == "verticalLines") {
        vertical_ = std::max<std::int64_t>(0, v.toInt());
    } else if (name == "horizontalLines") {
        horizontal_ = std::max<std::int64_t>(0, v.toInt());
    } else if (name == "automaticUpdate") {
        props[name] = v; // the game's scripts always update by themselves
    } else {
        Control::set(in, name, v);
    }
}

bool GraphControl::call(script::Interpreter& in, const std::string& name, const std::vector<Value>& a, Value& result) {
    result = Value();
    if (name == "update") {
        // FUN_100ab730: the scale grows with the values.
        head_ = (head_ + 1) % static_cast<std::size_t>(segments_);
        for (std::size_t i = 0; i < std::min(args.size(), kCurves); ++i) {
            const Value v = args[i].callable() ? in.call(args[i]) : args[i];
            if (v.isNull()) continue;
            Curve& c = curves_[i];
            if (c.values.empty()) c.values.assign(static_cast<std::size_t>(segments_), 0.0f);
            const float value = static_cast<float>(v.toFloat());
            c.values[head_] = value;
            max_ = std::max(max_, value);
            min_ = std::min(min_, value);
        }
        return true;
    }
    if (name == "reset") {
        for (Curve& c : curves_) c.values.clear();
        head_ = 0;
        min_ = max_ = 0;
        return true;
    }
    if (name == "setColor" || name == "getColor") {
        const std::int64_t i = a.empty() ? -1 : a[0].toInt();
        if (i < 0 || i >= static_cast<std::int64_t>(kCurves)) return true;
        std::uint32_t& color = curves_[static_cast<std::size_t>(i)].color;
        if (name == "getColor") result = Value(static_cast<std::int64_t>(color));
        else if (a.size() > 1) color = static_cast<std::uint32_t>(a[1].toInt());
        return true;
    }
    return Control::call(in, name, a, result);
}

GraphControl::Drawing GraphControl::drawing() const {
    // FUN_100ac4d0: the values take 80 % of the height, above its last tenth.
    Drawing d;
    const float w = static_cast<float>(width), h = static_cast<float>(height), b = borderWidth;
    const std::int64_t shown = segments_ - offset_;
    const float stepX = (w - 2 * b) / static_cast<float>(shown - 1);
    const bool range = min_ < max_;
    const float scaleY = range ? (h * 0.8f - 2 * b) / (max_ - min_) : 0;
    const float base = h * 0.9f - b + scaleY * min_; // where 0 is
    const auto y = [&](float value) { return base - scaleY * value; };
    const auto grid = [&](float alpha) { return (borderColor & 0xFFFFFFu) | static_cast<std::uint32_t>(std::lround(alpha * 255)) << 24; };

    // The lines of the grid (100ae7e0): one per point, the twelfth ones
    // stronger, counted from the newest.
    constexpr float kStrong = 0.4f, kWeak = 0.15f;
    if (vertical_ > 0)
        for (std::int64_t i = 0; i < shown; ++i) {
            const float x = b + static_cast<float>(i) * stepX;
            const bool strong = (shown - 1 - i) % vertical_ == 0;
            d.lines.push_back({x, b, x, h - b, grid(strong ? kStrong : kWeak * std::min(1.0f, 0.1f * stepX))});
        }
    if (horizontal_ > 1 && range) {
        // A step that is a power of their number and gives a fair count.
        const double n = static_cast<double>(horizontal_), span = static_cast<double>(max_ - min_);
        double scale = 1 / std::pow(n, 6);
        while (std::floor(span * scale) * 2 < n && scale < 1000) scale *= n;
        const auto count = static_cast<std::int64_t>((std::floor(span * scale) * 6 + 4) / 5) + 2;
        const auto first = static_cast<std::int64_t>(static_cast<double>(min_) * scale - 0.5) - count / 10;
        for (std::int64_t k = first; k < first + count; ++k) {
            const float at = y(static_cast<float>(static_cast<double>(k) / scale));
            if (at < 0 || at > h) continue;
            d.lines.push_back({b, at, w - b, at, grid(k % horizontal_ == 0 ? kStrong : kWeak * (1 - 1 / static_cast<float>(n)))});
        }
    }
    for (const Curve& c : curves_) {
        if (c.values.empty()) continue;
        const auto point = [&](std::int64_t i) { return y(c.values[(head_ + 1 + static_cast<std::size_t>(i + offset_)) % c.values.size()]); };
        for (std::int64_t i = 0; i + 1 < shown; ++i)
            d.lines.push_back({b + static_cast<float>(i) * stepX, point(i), b + static_cast<float>(i + 1) * stepX, point(i + 1), c.color});
    }

    // FUN_100adb50: the limits and zero at the left, unless too close to
    // zero, and the newest value of the first curve (at the right: assumed).
    const auto label = [&](float value, bool right) {
        d.labels.push_back({right ? w : 0, y(value), right, expandPattern(format_, {Value(static_cast<double>(value))})});
    };
    if (min_ <= 0 && max_ >= 0) label(0, false);
    if (range && !(min_ < 0 && -(max_ / min_) <= 0.2f)) label(max_, false);
    if (range && !(max_ > 0 && -(min_ / max_) <= 0.2f)) label(min_, false);
    if (!curves_[0].values.empty()) label(curves_[0].values[head_], true);
    return d;
}

} // namespace ocim::ui
