// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "render/Camera.h"
#include "sim/Simulation.h"

#include <optional>
#include <vector>

namespace ocim {

/// Where the player builds lines: a window, and marks drawn over the city.
class LinePanel {
public:
    /// Draws the window. Call once per frame.
    void draw(bool* open, Simulation& simulation, Camera& camera);
    /// Draws routes and places for stops over the city, `width` x `height` points large.
    void drawOverlay(const Simulation& simulation, const City& city, const Camera& camera, float width, float height, Vec2 mouse, bool mouseFree);
    /// A click on the city. True if it was used to build.
    bool click(Simulation& simulation, const City& city, const Camera& camera, float width, float height, Vec2 mouse);

    bool building() const { return building_ || laying_ || metro_ != MetroTool::None; }
    /// Escape: drops the rails' or the track's start, then leaves the tool.
    void stopBuilding() {
        building_ = false;
        if (railStart_) railStart_.reset();
        else laying_ = false;
        if (metroStart_) metroStart_.reset();
        else metro_ = MetroTool::None;
        metroPlanned_.reset();
    }
    /// R: turns the station about to be built by a quarter turn.
    void turn() {
        turn_ = (turn_ + 1) % 4;
        metroPlanned_.reset();
    }
    void reset() { *this = LinePanel(); }
    /// The stop under the mouse, to be drawn with the moving objects.
    std::optional<Agent> preview(const Simulation& simulation) const;

private:
    std::uint32_t line_ = Transit::kNone;
    bool building_ = false;
    int look_ = 1, vehicle_ = -1;
    std::uint32_t hovered_ = Transit::kNone;

    // Laying rails: from a first click to a second one.
    bool laying_ = false;
    std::optional<Vec3> railStart_, ground_;
    std::optional<Vec3> planned_; ///< where the mouse was for plan_
    MetroLayout::Plan plan_;

    // Building the metro: tracks from a first click to a second one, or a station.
    enum class MetroTool { None, Track, Station, Port };
    MetroTool metro_ = MetroTool::None;
    int track_ = 1;   ///< 0 ground, 1 underground, 2 elevated
    int level_ = 1;   ///< index in MetroLayout::kLevels
    int station_ = 0; ///< index in the build menu's metro stations
    int port_ = 0;    ///< 0 dock, 1 heliport
    int turn_ = 0;    ///< quarter turns of the station
    std::optional<Vec3> metroStart_, metroPlanned_;
    MetroLayout::Plan metroPlan_;
    Money metroCost_ = 0;
    void leaveTools() {
        building_ = laying_ = false;
        metro_ = MetroTool::None;
        railStart_.reset();
        planned_.reset();
        metroStart_.reset();
        metroPlanned_.reset();
    }
};

/// Point of the ground under a pixel, if any.
std::optional<Vec3> groundUnder(const City& city, const Camera& camera, float width, float height, Vec2 mouse);

} // namespace ocim
