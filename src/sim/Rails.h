// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sim/RoadNetwork.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim {

/// Where the ways of a road or rail tile leave it: the middle of the lane ends
/// on one side, and which way they point (0 to 7, 45 degrees apart, 0 along +x,
/// 2 along +z).
struct Port {
    Vec3 point;
    int dir = 0;
    float spread = 0; ///< metres between the outermost lane ends
};

/// Ports of a tile placed at `position`, turned by `yaw` (as Placement::yaw).
std::vector<Port> tilePorts(const std::vector<RoadNetwork::TileLane>& lanes, Vec3 position = {}, float yaw = 0);

/// A piece of rails and where it goes.
struct RailPiece {
    const ObjectDef* def = nullptr;
    Vec3 position;
    float yaw = 0;
};

/// The rail tiles of a map and their ports, to find the one that leaves a
/// place by given ports. In the original the engine picks the tile whose
/// `connections` match the directions of the track; here the piece is found by
/// its lanes, which also gives where it stands.
class RailSet {
public:
    RailSet(const Vfs& vfs, const ObjectCatalog& catalog);

    /// The piece whose ports are exactly these, or none.
    std::optional<RailPiece> fit(const std::vector<Port>& wanted) const;

    /// The rail tiles, each once.
    std::vector<const ObjectDef*> pieces() const;
    /// Lanes of a tile, cached by object.
    const std::vector<RoadNetwork::TileLane>& lanes(const ObjectDef& def) const;
    /// Spread of the rails' ports on each kind of road (small, large, avenue),
    /// from the straight pieces.
    float railSpread(int kind) const { return railSpread_[static_cast<std::size_t>(kind)]; }

private:
    struct Shape {
        const ObjectDef* def = nullptr;
        float yaw = 0;
        std::vector<Port> ports; ///< around the origin
    };
    const Vfs& vfs_;
    std::vector<Shape> shapes_;
    mutable std::unordered_map<const ObjectDef*, std::vector<RoadNetwork::TileLane>> lanes_;
    std::array<float, 3> railSpread_{};
};

/// The roads that can carry rails, one rail piece per road tile, and which of
/// their ports have rails. Measured on the 8 saved games with trams: of 761
/// road tiles with rails, 752 have the piece that RailSet::fit gives for the
/// ports the rails use, at the same place (opencim-cli rails). The rails' ports lie on the road's, with the same
/// spread, except on avenues, where the rails run in the middle.
class RailLayout {
public:
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;

    RailLayout(const Vfs& vfs, const City& city);

    /// A piece to lay, replacing what the tile had; without a model the rails go away.
    struct Change {
        std::uint32_t tile = 0;
        std::uint32_t ports = 0; ///< bits of the tile's ports that will have rails
        RailPiece piece;
    };
    struct Plan {
        std::vector<Change> changes;
        std::vector<Vec3> way; ///< ports passed, for drawing the track before it is laid
        std::string refusal;
    };
    /// Rails along the roads from the tile nearest `from` to the one nearest `to`.
    Plan plan(Vec3 from, Vec3 to) const;
    /// The piece the tool shows under the pointer before the button goes
    /// down: rails straight across the road tile there, or nothing where the
    /// tile already has rails. A refusal where no rails can start.
    Plan planAt(Vec3 at) const;
    /// Taking the rails of a tile away (FUN_100fa330): the tiles next to it get
    /// the piece without that connection, or lose their rails too.
    Plan planRemoval(std::uint32_t tile) const;
    /// Records a change once laid. `laid` is the caller's id for the piece.
    void apply(const Change& change, std::uint32_t laid);
    /// The caller's id of the piece on that tile, or kNone.
    std::uint32_t laidOn(std::uint32_t tile) const { return tiles_[tile].laid; }
    /// The map's own rails still on that tile, by their index in GridMap::items, or kNone.
    std::uint32_t itemOn(std::uint32_t tile) const { return tiles_[tile].item; }
    /// The tile with that piece of the caller's, or that item of the map, or kNone.
    std::uint32_t tileOfLaid(std::uint32_t laid) const;
    std::uint32_t tileOfItem(std::uint32_t item) const;

    std::uint32_t tileAt(Vec3 point, float reach = 20) const;
    std::size_t tileCount() const { return tiles_.size(); }
    const RailSet& set() const { return set_; }

private:
    struct Tile {
        const Placement* road = nullptr;
        std::vector<Port> ports;
        std::vector<std::pair<std::uint32_t, std::uint8_t>> links; ///< per port: the tile and port beyond, or kNone
        std::uint32_t rails = 0; ///< ports with rails
        bool fixed = false;      ///< rails of the map in several pieces, which stay as they are
        std::uint32_t item = kNone; ///< the map's own rails
        std::uint32_t laid = kNone;
    };
    /// Can the tile have rails on exactly these ports?
    bool carries(std::uint32_t tile, std::uint32_t ports) const;
    std::optional<RailPiece> piece(std::uint32_t tile, std::uint32_t ports) const;
    /// Ports with rails at an end of the track that comes by `port`.
    std::uint32_t endPorts(std::uint32_t tile, std::uint32_t port) const;

    RailSet set_;
    std::vector<Tile> tiles_;
    mutable std::unordered_map<std::uint64_t, std::optional<RailPiece>> fits_;
};

/// Kind of road for rails, from the tile's type: 0 small, 1 large, 2 avenue, -1 other.
int railKind(const ObjectDef& def);

} // namespace ocim
