// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/Timeline.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>

namespace ocim {
namespace {

constexpr std::uint32_t kTimeline = 0x07080000, kDay = 0x07081000;
constexpr std::uint32_t kPart = 0x2000000;
constexpr std::uint32_t kKeptFlags = 0x72500000; ///< the item flags a value leaves alone

Timeline::ItemRef readRef(ByteReader& r) {
    Timeline::ItemRef ref;
    ref.name = r.fixedString(32);
    ref.x = r.i16();
    ref.height = r.i16();
    ref.z = r.i16();
    ref.rotation = r.i16();
    ref.flags = r.u32();
    return ref;
}

void appendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

Timeline::Action readAction(std::uint32_t type, ByteReader r) {
    Timeline::Action a;
    a.type = type;
    switch (type) {
    case Timeline::Add:
    case Timeline::AddChild:
    case Timeline::Remove:
        a.item = readRef(r);
        if (type == Timeline::AddChild) a.parent = readRef(r);
        break;
    case Timeline::Value:
        a.item = readRef(r);
        a.value = r.u32();
        break;
    case Timeline::Label8:
    case Timeline::Label16:
        a.item = readRef(r);
        // 0x07081070: one byte a character (Latin-1); 0x07081071: UTF-8, as the
        // labels of the maps (FUN_10101200 widens the first, converts the second).
        while (!r.atEnd())
            if (const std::uint8_t c = r.u8()) {
                if (type == Timeline::Label8) appendUtf8(a.label, c);
                else a.label += static_cast<char>(c);
            } else {
                break;
            }
        break;
    case Timeline::Ground: {
        a.brush = static_cast<std::int8_t>(r.u8());
        a.radius = static_cast<std::int8_t>(r.u8());
        const std::uint16_t count = r.u16();
        a.strength = r.i16();
        a.spare = r.u16();
        for (std::uint16_t i = 0; i < count; ++i) {
            const std::int16_t x = r.i16();
            a.points.emplace_back(x, r.i16());
        }
        break;
    }
    case Timeline::WaterProfile:
    case Timeline::Water:
        a.item.x = r.i16();
        a.spare = r.u16();
        a.item.z = r.i16();
        a.value = r.u16();
        if (type == Timeline::WaterProfile && a.value > 2) throw FormatError("timeline: invalid water profile");
        break;
    default:
        break;
    }
    return a;
}

/// The map's items as the actions find them: by cell, those still there.
class Items {
public:
    Items(GridMap& map, const Timeline::Rules& rules) : map_(map), rules_(rules), alive_(map.items.size(), true) {
        for (std::size_t i = 0; i < map.names.size(); ++i) names_.emplace(map.names[i], static_cast<std::uint16_t>(i));
        if (map.labels.size() != map.items.size()) map.labels.resize(map.items.size());
        for (std::size_t i = 0; i < map.items.size(); ++i) byCell_[key(map.items[i].x, map.items[i].z)].push_back(static_cast<std::uint32_t>(i));
        for (std::size_t i = 0; i < map.items.size(); ++i)
            if (map.items[i].parent) children_[map.items[i].parent - 1].push_back(static_cast<std::uint32_t>(i));
        for (std::size_t i = 0; i < map.items.size(); ++i) index(static_cast<std::uint32_t>(i));
    }

    /// The item an action names: same object, cell and rotation; with `exact`, also
    /// the same height and part flag (FUN_101041e0, FUN_10103fc0).
    std::optional<std::uint32_t> find(const Timeline::ItemRef& ref, bool exact) const {
        const auto name = names_.find(ref.name);
        if (name == names_.end()) return std::nullopt;
        const auto it = byCell_.find(key(static_cast<std::uint16_t>(ref.x), static_cast<std::uint16_t>(ref.z)));
        if (it == byCell_.end()) return std::nullopt;
        for (const std::uint32_t i : it->second) {
            const GridMap::Item& item = map_.items[i];
            if (!alive_[i] || item.name != name->second || item.rotation != (ref.rotation & 3)) continue;
            if (exact && (item.height != ref.height || (item.flags & kPart) != (ref.flags & kPart))) continue;
            return i;
        }
        return std::nullopt;
    }

    std::uint32_t add(const Timeline::ItemRef& ref, std::optional<std::uint32_t> parent) {
        auto [name, added] = names_.emplace(ref.name, static_cast<std::uint16_t>(map_.names.size()));
        if (added) map_.names.push_back(ref.name);
        GridMap::Item item;
        item.name = name->second;
        item.rotation = static_cast<std::uint8_t>(ref.rotation & 3);
        item.x = static_cast<std::uint16_t>(ref.x);
        item.z = static_cast<std::uint16_t>(ref.z);
        item.height = ref.height;
        item.parent = parent ? *parent + 1 : 0;
        item.flags = ref.flags;
        item.timelineAdded = true;
        const auto index = static_cast<std::uint32_t>(map_.items.size());
        map_.items.push_back(item);
        map_.labels.emplace_back();
        alive_.push_back(true);
        byCell_[key(item.x, item.z)].push_back(index);
        if (parent) children_[*parent].push_back(index);
        this->index(index);
        return index;
    }

    /// Removes an item with what belongs to it (*assumed*: rails on a road go with it).
    /// `replaced`: something new takes its place.
    void remove(std::uint32_t i, bool replaced = false) {
        if (!alive_[i]) return;
        alive_[i] = false;
        const GridMap::Item& item = map_.items[i];
        if (replaced)
            taken.push_back({map_.names[item.name], static_cast<std::int16_t>(item.x), item.height, static_cast<std::int16_t>(item.z), item.rotation, item.flags & kPart});
        if (const auto it = children_.find(i); it != children_.end())
            for (const std::uint32_t c : it->second) remove(c, replaced);
    }

    /// Drops the removed items for good; parents and saved lines follow.
    void compact() {
        std::vector<std::uint32_t> moved(map_.items.size(), 0xFFFFFFFF);
        std::vector<GridMap::Item> items;
        std::vector<std::string> labels;
        for (std::size_t i = 0; i < map_.items.size(); ++i) {
            if (!alive_[i]) continue;
            moved[i] = static_cast<std::uint32_t>(items.size());
            GridMap::Item item = map_.items[i];
            if (item.parent) item.parent = moved[item.parent - 1] == 0xFFFFFFFF ? 0 : moved[item.parent - 1] + 1;
            items.push_back(item);
            labels.push_back(std::move(map_.labels[i]));
        }
        std::vector<std::uint32_t> globalStops{0};
        std::uint32_t nextGlobal = 1;
        for (GridMap::SavedLine& line : map_.lines) {
            std::vector<std::uint32_t> stops;
            std::vector<std::uint32_t> localStops{0};
            for (const std::uint32_t s : line.stops) {
                if (s < moved.size() && moved[s] != 0xffffffffu) {
                    stops.push_back(moved[s]);
                    localStops.push_back(static_cast<std::uint32_t>(stops.size()));
                    globalStops.push_back(nextGlobal++);
                } else {
                    localStops.push_back(0);
                    globalStops.push_back(0);
                }
            }
            const auto remapStop = [&](std::uint32_t ref) { return ref < localStops.size() ? localStops[ref] : 0u; };
            for (auto& vehicle : line.vehicles) {
                const auto last = remapStop(vehicle.lastStop + 1);
                vehicle.lastStop = last ? last - 1 : 0;
                vehicle.nativeNextStop = remapStop(vehicle.nativeNextStop);
                vehicle.nativeStandingStop = remapStop(vehicle.nativeStandingStop);
            }
            const auto history = [&](GridMap::SavedLine::History& data) {
                std::erase_if(data.use, [&](const auto& use) { return use.item >= moved.size() || moved[use.item] == 0xffffffffu; });
                for (auto& use : data.use) use.item = moved[use.item];
            };
            history(line.nativeHistory);
            if (line.history) history(*line.history);
            line.stops = std::move(stops);
        }
        const auto globalStop = [&](std::uint32_t ref) { return ref < globalStops.size() ? globalStops[ref] : 0u; };
        for (auto& citizen : map_.nativeCitizens) {
            for (auto* reference : {&citizen.home, &citizen.work, &citizen.start, &citizen.target})
                *reference = *reference < moved.size() ? moved[*reference] : 0xffffffffu;
            citizen.waitingStop = globalStop(citizen.waitingStop);
            for (auto& stop : citizen.routeStops) stop = globalStop(stop);
            if (std::find(citizen.routeStops.begin(), citizen.routeStops.end(), 0u) != citizen.routeStops.end()) {
                citizen.routeStops.clear();
                citizen.routeCursor = 0;
            }
        }
        const auto remapSegment = [&](std::uint32_t reference) {
            if (reference < 256 || reference >= 0x80000000u) return reference;
            const auto index = (reference >> 8) - 1;
            if (index >= moved.size() || moved[index] == 0xffffffffu) return 0u;
            return ((moved[index] + 1) << 8) | (reference & 255);
        };
        for (auto& vehicle : map_.nativeVehicles) {
            vehicle.current = remapSegment(vehicle.current);
            vehicle.next = remapSegment(vehicle.next);
            for (auto& segment : vehicle.routeAhead) segment = remapSegment(segment);
        }
        map_.items = std::move(items);
        map_.labels = std::move(labels);
    }

    bool knows(const std::string& name) const { return names_.count(name) != 0; }

    /// Looks for what stands where the item was added (FUN_10105a50): what it
    /// takes the place of goes, with the whole it is a part of. False when the
    /// item gives way instead, and is taken back.
    bool settle(std::uint32_t added) {
        if (!rules_.meet) return true;
        const std::uint32_t whole = root(added);
        std::vector<std::uint32_t> displaced;
        bool leftOut = false;
        forBlocks(added, [&](std::vector<std::uint32_t>& block) {
            for (const std::uint32_t i : block) {
                if (leftOut || !alive_[i] || i == added || root(i) == whole) continue;
                const Timeline::Meeting m = rules_.meet(map_, i, added);
                if (m == Timeline::Meeting::TakesPlace) displaced.push_back(root(i));
                if (m == Timeline::Meeting::Hides) displaced.push_back(i);
                leftOut = m == Timeline::Meeting::LeftOut;
            }
        });
        if (leftOut) {
            remove(added);
            return false;
        }
        for (const std::uint32_t i : displaced) remove(i, true);
        if (rules_.fit) rules_.fit(map_, added);
        clear(added);
        return true;
    }

    /// FUN_100c1570: the optional items the new item deletes as it is created.
    void clear(std::uint32_t added) {
        if (!rules_.clears || !rules_.extent) return;
        const GridMap::Item& item = map_.items[added];
        const auto [w, l] = rules_.extent(map_.names[item.name], item.rotation);
        const int m = rules_.reach ? rules_.reach(map_, added) : 1;
        std::vector<std::uint32_t> gone;
        // The blocks of 16 cells round the extent, one more on each side (FUN_100c1570).
        for (int z = std::max(0, ((item.z - m) >> 4) - 1); z <= ((item.z + l + m) >> 4) + 1; ++z)
            for (int x = std::max(0, ((item.x - m) >> 4) - 1); x <= ((item.x + w + m) >> 4) + 1; ++x) {
                const auto it = blocks_.find(key(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(z)));
                if (it == blocks_.end()) continue;
                for (const std::uint32_t i : it->second) {
                    if (!alive_[i] || i == added || std::find(gone.begin(), gone.end(), i) != gone.end()) continue;
                    const auto previous = map_.items[i].height;
                    bool hidden = rules_.clears(map_, added, i);
                    // Settling a prop on the new ground can move it into a
                    // neighbouring structure, even outside the new footprint.
                    if (!hidden && previous != map_.items[i].height) {
                        forBlocks(i, [&](const auto& neighbours) {
                            for (const auto j : neighbours) {
                                if (hidden) break;
                                if (alive_[j] && root(j) != root(i))
                                    hidden = rules_.meet(map_, j, i) == Timeline::Meeting::LeftOut;
                            }
                        });
                    }
                    if (hidden) gone.push_back(i);
                }
            }
        for (const std::uint32_t i : gone) remove(i);
    }

    std::vector<Timeline::ItemRef> taken; ///< what settle() took away

private:
    static std::uint32_t key(std::uint16_t x, std::uint16_t z) { return std::uint32_t(x) << 16 | z; }
    /// The item a part belongs to.
    std::uint32_t root(std::uint32_t i) const {
        while (map_.items[i].parent && (map_.items[i].flags & kPart)) i = map_.items[i].parent - 1;
        return i;
    }
    /// The blocks of 16 cells an item touches, with the cells round it.
    void forBlocks(std::uint32_t i, const auto& visit) {
        const GridMap::Item& item = map_.items[i];
        const auto [w, l] = rules_.extent(map_.names[item.name], item.rotation);
        for (int z = std::max(0, item.z - 1) >> 4; z <= (item.z + l) >> 4; ++z)
            for (int x = std::max(0, item.x - 1) >> 4; x <= (item.x + w) >> 4; ++x)
                visit(blocks_[key(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(z))]);
    }
    void index(std::uint32_t i) {
        if (rules_.extent) forBlocks(i, [i](std::vector<std::uint32_t>& block) { block.push_back(i); });
    }

    GridMap& map_;
    const Timeline::Rules& rules_;
    std::vector<bool> alive_;
    std::unordered_map<std::string, std::uint16_t> names_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> byCell_, blocks_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> children_;
};

/// The ground brush of the editor (FUN_10101800, mode 0).
class Brush {
public:
    explicit Brush(GridMap& map) : map_(map) {}

    void stroke(const Timeline::Action& a) {
        const int r = a.radius;
        const int r2 = r * r;
        const auto weight = [&](int d2) {
            // (sin((t + 0.5) pi) + 1) / 2, t the squared distance over the squared
            // radius. As the engine's x87 code (0x10101904): the argument in double,
            // pi a float constant, the sine and the weight stored as floats.
            const double angle = (static_cast<double>(d2) / static_cast<double>(std::max(1, r2)) + 0.5) * static_cast<double>(3.14159274f);
            const auto s = static_cast<float>(std::sin(angle));
            return static_cast<float>((static_cast<double>(s) + 1.0) * 0.5);
        };
        // The amount the engine adds (_ftol: towards zero).
        const auto amount = [](int value, float w) { return static_cast<int>(static_cast<double>(static_cast<float>(value)) * static_cast<double>(w)); };
        // The cells on both sides of the middle count as at distance 0.
        const auto near = [](int d) { return d >= 1 ? d - 1 : d; };
        const int kind = a.brush;
        for (const auto& [px, pz] : a.points) {
            if (kind == 0x14 || kind == 0x16) {
                for (int dz = -r; dz <= r + 1; ++dz)
                    for (int dx = -r; dx <= r + 1; ++dx) {
                        GridMap::Cell* c = cell(px + dx, pz + dz);
                        const int d2 = near(dz) * near(dz) + near(dx) * near(dx);
                        if (!c || d2 > r2 || (c->attributes & 0x1000)) continue;
                        const float w = weight(d2);
                        if (kind == 0x14) {
                            c->height = static_cast<std::int16_t>(std::max(-0x600, c->height + amount(a.strength, w)));
                        } else if (!(c->attributes & 0x28)) {
                            // Grass wear; the engine draws (rand() & 31) + 68 where 84 stands.
                            const int worn = static_cast<int>(84.0f * static_cast<float>(a.strength) * w * -0.0001f);
                            const int v = std::clamp(static_cast<int>(c->attributes & 7) - worn, 0, 7);
                            c->attributes = static_cast<std::uint16_t>((c->attributes & 0xFFF8) | v);
                        }
                    }
            } else if (kind == 0x15) {
                smooth(px, pz, r);
            } else {
                for (int dz = -r; dz <= r + 1; ++dz)
                    for (int dx = -r; dx <= r + 1; ++dx) {
                        GridMap::Cell* c = cell(px + dx, pz + dz);
                        if (!c) continue;
                        const int d2 = near(dz) * near(dz) + near(dx) * near(dx);
                        if (kind == 0x13 && d2 <= r2 && !(c->attributes & 0x1000))
                            c->height = static_cast<std::int16_t>(c->height + amount(a.strength - c->height, weight(d2)));
                        if (dx * dx + dz * dz > (r + 1) * (r + 1) || dz > r || dx > r) continue;
                        std::uint16_t& at = c->attributes;
                        if (kind >= 1 && kind <= 8) at = static_cast<std::uint16_t>((at & 0xFF98) | (kind - 1) | 8); // yard paving
                        else if (kind == 9) at &= 0xFFF0;
                        else if (kind >= 10 && kind <= 17) at = static_cast<std::uint16_t>((at & 0xFFF0) | (kind - 10) | 0x20); // field
                        else if (kind == 0x12) at &= 0xFFD8;
                    }
            }
            if (kind == 0x13 || kind == 0x14 || kind == 0x15) dry(px, pz, r);
        }
    }

private:
    GridMap::Cell* cell(int x, int z) {
        if (x < 0 || z < 0 || x >= static_cast<int>(map_.width) || z >= static_cast<int>(map_.depth)) return nullptr;
        return &map_.cells[std::size_t(z) * map_.width + std::size_t(x)];
    }

    /// Each height becomes the mean of itself and its four neighbours, as they were.
    void smooth(int px, int pz, int r) {
        const int n = 2 * r + 5;
        std::vector<int> before(std::size_t(n) * n, INT32_MIN);
        for (int dz = -r - 2; dz <= r + 2; ++dz)
            for (int dx = -r - 2; dx <= r + 2; ++dx)
                if (const GridMap::Cell* c = cell(px + dx, pz + dz)) before[std::size_t(dz + r + 2) * n + std::size_t(dx + r + 2)] = c->height;
        const auto at = [&](int dx, int dz) { return before[std::size_t(dz + r + 2) * n + std::size_t(dx + r + 2)]; };
        const auto near = [](int d) { return d >= 1 ? d - 1 : d; };
        for (int dz = -r; dz <= r + 1; ++dz)
            for (int dx = -r; dx <= r + 1; ++dx) {
                GridMap::Cell* c = cell(px + dx, pz + dz);
                if (!c || near(dz) * near(dz) + near(dx) * near(dx) > r * r || (c->attributes & 0x1000)) continue;
                int sum = 0, count = 0;
                for (const auto [ox, oz] : {std::pair{0, 0}, {0, -1}, {-1, 0}, {0, 1}, {1, 0}})
                    if (const int h = at(dx + ox, dz + oz); h != INT32_MIN) {
                        sum += h;
                        ++count;
                    }
                if (count) c->height = static_cast<std::int16_t>(sum / count);
            }
    }

    /// Water cells whose corners all rose above the water stop being water.
    void dry(int px, int pz, int r) {
        for (int dz = -r; dz <= r + 1; ++dz)
            for (int dx = -r; dx <= r + 1; ++dx) {
                const int x = px + dx, z = pz + dz;
                GridMap::Cell* c = cell(x, z);
                if (!c || !(c->attributes & 0x2000) || c->height <= -0x141) continue;
                const GridMap::Cell* e = cell(x + 1, z);
                const GridMap::Cell* s = cell(x, z + 1);
                const GridMap::Cell* se = cell(x + 1, z + 1);
                if ((e ? e : c)->height > -0x141 && (s ? s : c)->height > -0x141 && (se ? se : c)->height > -0x141) c->attributes &= 0xDFFF;
            }
    }

    GridMap& map_;
};

} // namespace

std::array<std::uint32_t, 4> Timeline::stroke(GridMap& map, const Action& a) {
    if (a.type != Ground || a.points.empty()) return {0, 0, 0, 0};
    Brush(map).stroke(a);
    // The cells round each point the brush reaches, and one more for smoothing.
    const int r = a.radius + 3;
    int x0 = INT32_MAX, z0 = INT32_MAX, x1 = INT32_MIN, z1 = INT32_MIN;
    for (const auto& [px, pz] : a.points) {
        x0 = std::min(x0, px - r), z0 = std::min(z0, pz - r);
        x1 = std::max(x1, px + r + 1), z1 = std::max(z1, pz + r + 1);
    }
    const auto clampTo = [](int v, std::uint32_t n) { return static_cast<std::uint32_t>(std::clamp(v, 0, static_cast<int>(n))); };
    return {clampTo(x0, map.width), clampTo(z0, map.depth), clampTo(x1, map.width), clampTo(z1, map.depth)};
}

Timeline Timeline::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != kTimeline) throw FormatError("timeline: unexpected chunk");
    ByteReader r(file.view(file.u32()));
    Timeline t;
    t.lastDay = r.u32();
    t.savedDay = r.u32();
    while (r.remaining() >= 8) {
        const std::uint32_t type = r.u32();
        ByteReader day(r.view(r.u32()));
        if (type != kDay) continue;
        Day d;
        d.day = day.u32();
        day.skip(4);
        while (day.remaining() >= 8) {
            const std::uint32_t groupType = day.u32();
            ByteReader group(day.view(day.u32()));
            Changes g;
            if (groupType == Group) {
                g.name = group.fixedString(32);
                while (group.remaining() >= 8) {
                    const std::uint32_t actionType = group.u32();
                    g.actions.push_back(readAction(actionType, ByteReader(group.view(group.u32()))));
                }
            } else {
                // An action of its own, such as a stroke of the ground brush.
                g.lone = true;
                g.actions.push_back(readAction(groupType, group));
            }
            d.groups.push_back(std::move(g));
        }
        t.days.push_back(std::move(d));
    }
    return t;
}

namespace {

class Writer {
public:
    Bytes out;
    void u8(std::uint8_t v) { out.push_back(v); }
    void u16(std::uint16_t v) { u8(static_cast<std::uint8_t>(v)), u8(static_cast<std::uint8_t>(v >> 8)); }
    void u32(std::uint32_t v) { u16(static_cast<std::uint16_t>(v)), u16(static_cast<std::uint16_t>(v >> 16)); }
    void i16(std::int16_t v) { u16(static_cast<std::uint16_t>(v)); }
    void fixed(const std::string& s, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) u8(i < s.size() && i + 1 < size ? static_cast<std::uint8_t>(s[i]) : 0);
    }
    std::size_t open(std::uint32_t type) {
        u32(type);
        u32(0);
        return out.size();
    }
    void close(std::size_t body) {
        const auto size = static_cast<std::uint32_t>(out.size() - body);
        for (int i = 0; i < 4; ++i) out[body - 4 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(size >> (8 * i));
    }
    void ref(const Timeline::ItemRef& r) {
        fixed(r.name, 32);
        i16(r.x);
        i16(r.height);
        i16(r.z);
        i16(r.rotation);
        u32(r.flags);
    }
    void action(const Timeline::Action& a) {
        const std::size_t body = open(a.type);
        switch (a.type) {
        case Timeline::Add:
        case Timeline::AddChild:
        case Timeline::Remove:
            ref(a.item);
            if (a.type == Timeline::AddChild) ref(a.parent.value_or(Timeline::ItemRef{}));
            break;
        case Timeline::Value:
            ref(a.item);
            u32(a.value);
            break;
        case Timeline::Label8:
        case Timeline::Label16:
            ref(a.item);
            if (a.type == Timeline::Label16) {
                for (const char c : a.label) u8(static_cast<std::uint8_t>(c));
            } else {
                // Back to one byte a character.
                for (std::size_t i = 0; i < a.label.size(); ++i) {
                    const auto c = static_cast<std::uint8_t>(a.label[i]);
                    if (c < 0x80 || i + 1 >= a.label.size()) u8(c < 0x80 ? c : '?');
                    else if ((c & 0xE0) == 0xC0) u8(static_cast<std::uint8_t>(((c & 0x1F) << 6) | (static_cast<std::uint8_t>(a.label[++i]) & 0x3F)));
                    else {
                        u8('?');
                        while (i + 1 < a.label.size() && (static_cast<std::uint8_t>(a.label[i + 1]) & 0xC0) == 0x80) ++i;
                    }
                }
            }
            // Ended by NUL, then zeros up to 4 bytes, as in every timeline of the game.
            do u8(0);
            while ((out.size() - body) % 4);
            break;
        case Timeline::Ground:
            u8(static_cast<std::uint8_t>(a.brush));
            u8(static_cast<std::uint8_t>(a.radius));
            u16(static_cast<std::uint16_t>(a.points.size()));
            i16(a.strength);
            u16(a.spare);
            for (const auto& [x, z] : a.points) i16(x), i16(z);
            break;
        case Timeline::WaterProfile:
        case Timeline::Water:
            i16(a.item.x);
            u16(a.spare);
            i16(a.item.z);
            u16(static_cast<std::uint16_t>(a.value));
            break;
        default:
            break;
        }
        close(body);
    }
};

} // namespace

Bytes Timeline::write() const {
    Writer w;
    const std::size_t root = w.open(kTimeline);
    w.u32(lastDay);
    w.u32(savedDay);
    for (const Day& d : days) {
        const std::size_t day = w.open(kDay);
        w.u32(d.day);
        w.u32(0);
        for (const Changes& g : d.groups) {
            if (g.lone && g.actions.size() == 1) {
                w.action(g.actions.front());
                continue;
            }
            const std::size_t group = w.open(Group);
            w.fixed(g.name, 32);
            for (const Action& a : g.actions) w.action(a);
            w.close(group);
        }
        w.close(day);
    }
    w.close(root);
    return w.out;
}

void Timeline::setSavedDay(Bytes& file, std::uint32_t day) {
    if (file.size() < 16) return;
    for (int i = 0; i < 4; ++i) file[12 + i] = static_cast<std::uint8_t>(day >> (8 * i));
}

bool Timeline::changes(std::uint32_t from, std::uint32_t to) const {
    return std::any_of(days.begin(), days.end(), [&](const Day& d) { return d.day >= from && d.day <= to && !d.groups.empty(); });
}

std::vector<std::pair<std::uint32_t, const Timeline::Action*>> Timeline::ordered(std::uint32_t from, std::uint32_t to) const {
    // The groups of a day, in the file's order: the engine keeps them in a list and
    // applies them from the last one, each from its last action (FUN_10105560, FUN_10105460).
    std::map<std::uint32_t, std::vector<const Changes*>> byDay;
    for (const Day& d : days)
        if (d.day >= from && d.day <= to)
            for (const Changes& g : d.groups) byDay[d.day].push_back(&g);
    std::vector<std::pair<std::uint32_t, const Action*>> out;
    for (const auto& [day, groups] : byDay)
        for (auto g = groups.rbegin(); g != groups.rend(); ++g)
            for (auto a = (*g)->actions.rbegin(); a != (*g)->actions.rend(); ++a) out.emplace_back(day, &*a);
    return out;
}

Timeline::Report Timeline::apply(GridMap& map, std::uint32_t from, std::uint32_t to, const Rules& rules) const {
    Report report;
    const auto actions = ordered(from, to);
    if (actions.empty()) return report;
    Items items(map, rules);
    Brush brush(map);
    const auto miss = [&](const Action& a, const ItemRef& ref, std::uint32_t day) {
        ++report.missing;
        if (report.notFound.size() < 4000)
            report.notFound.push_back("day " + std::to_string(day) + " " + std::to_string(a.type & 0xFF) + " " + ref.name + " " + std::to_string(ref.x) + "," +
                                      std::to_string(ref.z) + " h" + std::to_string(ref.height) + " r" + std::to_string(ref.rotation) + " f" +
                                      std::to_string(ref.flags));
    };
    for (const auto& [day, a] : actions) {
        switch (a->type) {
        case Add:
        case AddChild: {
            std::optional<std::uint32_t> parent;
            if (a->parent) {
                parent = items.find(*a->parent, false);
                if (!parent) {
                    miss(*a, *a->parent, day);
                    break;
                }
            }
            report.unknownNames += !items.knows(a->item.name);
            if (items.settle(items.add(a->item, parent))) ++report.added;
            else ++report.leftOut;
            break;
        }
        case Remove:
            if (const auto i = items.find(a->item, false)) {
                items.remove(*i);
                ++report.removed;
            } else {
                miss(*a, a->item, day);
            }
            break;
        case Value:
            if (const auto i = items.find(a->item, true)) {
                map.items[*i].flags = (map.items[*i].flags & kKeptFlags) | a->value;
                ++report.valued;
            } else {
                miss(*a, a->item, day);
            }
            break;
        case Label8:
        case Label16:
            if (const auto i = items.find(a->item, true)) {
                map.labels[*i] = a->label;
                ++report.labelled;
            } else {
                miss(*a, a->item, day);
            }
            break;
        case Ground:
            brush.stroke(*a);
            ++report.strokes;
            break;
        case WaterProfile:
            if (a->value <= 2) map.setWaterKind(a->item.x, a->item.z, static_cast<GridMap::WaterKind>(a->value));
            break;
        case Water: {
            // FUN_10101020: the cell gets water, or loses it, when a corner is
            // deep enough (as the editor's tool, FUN_100c0440).
            const int x = a->item.x, z = a->item.z;
            if (x < 0 || z < 0 || x + 1 >= static_cast<int>(map.width) || z + 1 >= static_cast<int>(map.depth)) break;
            const auto h = [&](int cx, int cz) { return map.cells[static_cast<std::size_t>(cz) * map.width + static_cast<std::size_t>(cx)].height; };
            if (h(x, z) >= -0x140 && h(x + 1, z) >= -0x140 && h(x, z + 1) >= -0x140 && h(x + 1, z + 1) >= -0x140) break;
            std::uint16_t& attributes = map.cells[static_cast<std::size_t>(z) * map.width + static_cast<std::size_t>(x)].attributes;
            attributes = static_cast<std::uint16_t>(a->value ? attributes | 0x2000u : attributes & ~0x2000u);
            break;
        }
        default:
            break;
        }
    }
    items.compact();
    report.taken = std::move(items.taken);
    return report;
}

} // namespace ocim
