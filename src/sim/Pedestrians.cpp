// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Pedestrians.h"
#include "core/Parallel.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace ocim {

Pavements Pavements::build(const City& city, const RoadNetwork& network) {
    Pavements p;
    p.width = city.map.width;
    p.depth = city.map.depth;
    p.cellSize = city.map.cellSize;
    p.walkable.assign(std::size_t(p.width) * p.depth, 0);
    p.cost.assign(p.walkable.size(), 0);
    for (std::size_t i = 0; i < p.cost.size(); ++i)
        if (const auto& cell = city.map.cells[i]; !cell.water() && cell.coverMask() != 15) p.cost[i] = kOpen;
    for (const Placement& o : city.placements) {
        const bool alley = o.def->type == "GRID_ITEM_ALLEY";
        // Only tiles that lie on the ground: not bridges or ramps.
        if (!o.def->covers || (!alley && !isCarRoad(*o.def)) || o.def->type.ends_with("RAMP") || o.def->type == "GRID_ITEM_EXPRESS_ROAD") continue;
        const bool swap = static_cast<int>(std::lround(o.yaw / (kPi / 2))) & 1;
        const int w = swap ? o.def->length : o.def->width, l = swap ? o.def->width : o.def->length;
        const int x0 = static_cast<int>(std::lround(o.position.x / p.cellSize - static_cast<float>(w) / 2));
        const int z0 = static_cast<int>(std::lround(o.position.z / p.cellSize - static_cast<float>(l) / 2));
        for (int z = std::max(0, z0); z < std::min(z0 + l, static_cast<int>(p.depth)); ++z)
            for (int x = std::max(0, x0); x < std::min(x0 + w, static_cast<int>(p.width)); ++x) {
                const auto& cell = city.map.cell(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z));
                if (cell.coverMask() == 15 && !cell.water()) p.walkable[static_cast<std::size_t>(z) * p.width + static_cast<std::size_t>(x)] = 1;
            }
    }
    for (std::size_t i = 0; i < p.cost.size(); ++i)
        if (p.walkable[i]) p.cost[i] = kPavement;
    // Keep 2.2 m between a cell's centre and the middle of any lane.
    const auto& segments = network.segments();
    for (std::uint32_t i = 0; i < segments.size(); ++i) {
        const std::uint8_t effort = network.lanes()[segments[i].lane].intersection ? kJunction : kRoadway;
        const int steps = std::max(1, static_cast<int>(std::ceil(segments[i].length / 0.75f)));
        for (int k = 0; k <= steps; ++k) {
            const Vec3 q = network.position(i, segments[i].length * static_cast<float>(k) / static_cast<float>(steps));
            const int cx = static_cast<int>(q.x / p.cellSize), cz = static_cast<int>(q.z / p.cellSize);
            for (int z = std::max(0, cz - 1); z <= std::min(cz + 1, static_cast<int>(p.depth) - 1); ++z)
                for (int x = std::max(0, cx - 1); x <= std::min(cx + 1, static_cast<int>(p.width) - 1); ++x) {
                    const float dx = (static_cast<float>(x) + 0.5f) * p.cellSize - q.x, dz = (static_cast<float>(z) + 0.5f) * p.cellSize - q.z;
                    if (dx * dx + dz * dz >= 2.2f * 2.2f) continue;
                    const std::size_t cell = static_cast<std::size_t>(z) * p.width + static_cast<std::size_t>(x);
                    p.walkable[cell] = 0;
                    if (p.cost[cell] && p.cost[cell] != kJunction) p.cost[cell] = effort;
                }
        }
    }
    p.findAreas();
    return p;
}

void Pavements::findAreas() {
    // The areas: a walk goes from cell to cell side by side (it may not cut
    // a corner), so cells joined that way are those it can link.
    area.assign(cost.size(), 0);
    std::vector<std::uint32_t> todo;
    std::uint32_t areas = 0;
    for (std::uint32_t start = 0; start < cost.size(); ++start) {
        if (!cost[start] || area[start]) continue;
        area[start] = ++areas;
        todo.push_back(start);
        while (!todo.empty()) {
            const std::uint32_t i = todo.back();
            todo.pop_back();
            const std::uint32_t x = i % width, z = i / width;
            const auto join = [&](std::uint32_t k) {
                if (cost[k] && !area[k]) {
                    area[k] = areas;
                    todo.push_back(k);
                }
            };
            if (x > 0) join(i - 1);
            if (x + 1 < width) join(i + 1);
            if (z > 0) join(i - width);
            if (z + 1 < depth) join(i + width);
        }
    }
}

std::int64_t Pavements::closest(Vec3 point, int reach) const {
    const int x0 = static_cast<int>(point.x / cellSize), z0 = static_cast<int>(point.z / cellSize);
    std::int64_t best = -1;
    int least = reach * reach + 1;
    for (int z = std::max(0, z0 - reach); z <= std::min(z0 + reach, static_cast<int>(depth) - 1); ++z)
        for (int x = std::max(0, x0 - reach); x <= std::min(x0 + reach, static_cast<int>(width) - 1); ++x) {
            const std::size_t i = static_cast<std::size_t>(z) * width + static_cast<std::size_t>(x);
            if (cost[i] != kPavement && cost[i] != kOpen) continue;
            // Prefer the street side of a building.
            const int d = (x - x0) * (x - x0) + (z - z0) * (z - z0) + (cost[i] == kOpen ? 20 : 0);
            if (d < least) {
                least = d;
                best = static_cast<std::int64_t>(i);
            }
        }
    return best;
}

std::vector<std::uint32_t> Pavements::path(std::uint32_t from, std::uint32_t to, Search& s) const {
    if (apart(from, to)) return {}; // nothing joins them
    // What the search knows of each cell, kept from one search to the next:
    // a cell counts only when it carries the number of this search (twice
    // the number, plus one once it is done with).
    if (s.cells.size() != cost.size()) {
        s.cells.assign(cost.size(), {});
        s.round = 0;
    }
    if (++s.round >= 0x7FFFFFFF) {
        for (Search::Cell& c : s.cells) c.mark = 0;
        s.round = 1;
    }
    const std::uint32_t open = s.round * 2, done = open + 1;
    const int tx = static_cast<int>(to % width), tz = static_cast<int>(to / width);
    // The least it can still cost: steps side by side and corner to corner
    // along pavement, the cheapest cells.
    const auto left = [&](int x, int z) {
        const auto dx = static_cast<float>(std::abs(x - tx)), dz = static_cast<float>(std::abs(z - tz));
        return (std::max(dx, dz) + 0.414f * std::min(dx, dz)) * kPavement;
    };
    const float straight = left(static_cast<int>(from % width), static_cast<int>(from / width));
    // Beyond 250 m (walks that only the realistic city shows), the estimate
    // weighs half as much again and the detour is shorter: the way found may
    // be a little longer than the best, but far fewer cells are searched, and
    // a search that finds nothing gives up sooner (the walker is then there at
    // once, as in the original).
    const bool longWalk = straight > 250.0f / cellSize * kPavement;
    const float greed = longWalk ? 1.5f : 1.0f;
    const float limit = (longWalk ? 1.6f : 3.0f) * straight + 40 * kPavement;
    std::size_t budget = longWalk ? static_cast<std::size_t>(straight / kPavement) * 40 : static_cast<std::size_t>(-1);
    // The cells to look at, by what their way would cost at least, a
    // quarter of a pavement cell to a bucket: never more than the limit
    // times the greed. The last one put in a bucket comes out first.
    const auto bucketOf = [&](float guess) { return static_cast<std::size_t>(guess * (4.0f / kPavement)); };
    const std::size_t buckets = bucketOf(limit * greed) + 2;
    if (s.buckets.size() < buckets) s.buckets.resize(buckets);
    std::size_t first = 0, last = 0; // the buckets that may hold cells
    const auto push = [&](float guess, std::uint32_t k) {
        const std::size_t b = std::min(bucketOf(guess), buckets - 1);
        s.buckets[b].push_back(k);
        first = std::min(first, b);
        last = std::max(last, b);
    };
    const auto finish = [&](std::vector<std::uint32_t> way) {
        for (std::size_t b = first; b <= last; ++b) s.buckets[b].clear();
        return way;
    };
    s.cells[from] = {open, from, 0};
    first = last = bucketOf(straight * greed);
    s.buckets[first].push_back(from);
    const auto w = static_cast<int>(width), d = static_cast<int>(depth);
    const auto effort = [&](int cx, int cz) -> std::uint8_t {
        return cx < 0 || cz < 0 || cx >= w || cz >= d ? 0 : cost[static_cast<std::size_t>(cz) * width + static_cast<std::size_t>(cx)];
    };
    while (true) {
        while (first <= last && s.buckets[first].empty()) ++first;
        if (first > last) break;
        const std::uint32_t i = s.buckets[first].back();
        s.buckets[first].pop_back();
        Search::Cell& n = s.cells[i];
        if (n.mark == done) continue;
        n.mark = done;
        if (budget-- == 0) break;
        if (i == to) {
            std::vector<std::uint32_t> way;
            for (std::uint32_t k = to; k != from; k = s.cells[k].before) way.push_back(k);
            return finish(std::move(way));
        }
        const float spent = n.cost;
        const int x = static_cast<int>(i % width), z = static_cast<int>(i / width);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const std::uint8_t e = effort(x + dx, z + dz);
                if ((!dx && !dz) || !e) continue;
                if (dx && dz && (!effort(x + dx, z) || !effort(x, z + dz))) continue; // no cutting of corners
                const float total = spent + static_cast<float>(e) * (dx && dz ? 1.414f : 1.0f);
                const float rest = left(x + dx, z + dz);
                if (total + rest > limit) continue;
                const std::uint32_t k = static_cast<std::uint32_t>(z + dz) * width + static_cast<std::uint32_t>(x + dx);
                Search::Cell& c = s.cells[k];
                if (c.mark == done || (c.mark == open && c.cost <= total)) continue;
                c = {open, i, total};
                push(total + greed * rest, k);
            }
    }
    return finish({});
}

/// Threads that look for the ways of departSoon(), each with a search of
/// its own. The simulation's thread takes its share of the work while it
/// waits for them.
struct Pedestrians::Workers {
    explicit Workers(const Pavements& network) : pavements(network) {
        const unsigned cores = std::thread::hardware_concurrency();
        const unsigned count = cores > 1 ? std::min(cores - 1, 6u) : 0u;
        for (unsigned i = 0; i < count; ++i)
            threads.emplace_back([this] {
                Pavements::Search search;
                while (Soon* job = take(true)) run(*job, search);
            });
    }
    ~Workers() {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        for (std::thread& t : threads) t.join();
    }
    void add(Soon* job) {
        {
            const std::lock_guard lock(mutex);
            queue.push_back(job);
            ++unfinished;
        }
        wake.notify_one();
    }
    /// The next way to look for; when there is none, null at once or, for a
    /// worker, once there is one or the workers stop.
    Soon* take(bool wait) {
        std::unique_lock lock(mutex);
        if (wait) wake.wait(lock, [&] { return stopping || next < queue.size(); });
        if (next >= queue.size()) return nullptr;
        return queue[next++];
    }
    void run(Soon& job, Pavements::Search& search) {
        job.path = pavements.path(job.start, job.end, search);
        const std::lock_guard lock(mutex);
        if (--unfinished == 0) finished.notify_all();
    }
    /// Until every way asked for is known.
    void finish(Pavements::Search& search) {
        while (Soon* job = take(false)) run(*job, search);
        std::unique_lock lock(mutex);
        finished.wait(lock, [&] { return unfinished == 0; });
        queue.clear();
        next = 0;
    }

    const Pavements& pavements;
    std::vector<std::thread> threads;
    std::mutex mutex;
    std::condition_variable wake, finished;
    std::vector<Soon*> queue;
    std::size_t next = 0, unfinished = 0;
    bool stopping = false;
};

Pedestrians::~Pedestrians() = default;

Pedestrians::Pedestrians(Pavements pavements, std::vector<Model> models, std::vector<float> cellWeights, std::uint64_t seed)
    : pavements_(std::move(pavements)), models_(std::move(models)), workers_(std::make_unique<Workers>(pavements_)), random_(seed) {
    float total = 0;
    for (std::uint32_t i = 0; i < pavements_.walkable.size(); ++i) {
        const float weight = i < cellWeights.size() ? cellWeights[i] : 1;
        if (!pavements_.walkable[i] || weight <= 0) continue;
        total += weight;
        cells_.push_back(i);
        cumulative_.push_back(total);
    }
}

Vec3 Pedestrians::goal(const Person& p) const {
    if (p.nativeRoute) return p.nativePath.empty() ? p.position : p.nativePath.back();
    // Keep to one's own side so that people do not walk in single file.
    const float l = std::sqrt(static_cast<float>(p.dx * p.dx + p.dz * p.dz));
    const float ox = l > 0 ? -static_cast<float>(p.dz) / l * p.side : 0, oz = l > 0 ? static_cast<float>(p.dx) / l * p.side : 0;
    return {(static_cast<float>(p.x) + 0.5f) * pavements_.cellSize + ox, 0, (static_cast<float>(p.z) + 0.5f) * pavements_.cellSize + oz};
}

int Pedestrians::modelOf(std::uint32_t citizen, std::uint8_t kind) const {
    if (citizen < nativeModels_.size() && nativeModels_[citizen] >= 0) {
        const auto model = static_cast<std::size_t>(nativeModels_[citizen]);
        if (model < models_.size() && (models_[model].users(modelMask_) >> kind & 1u)) return static_cast<int>(model);
    }
    std::uint32_t suited = 0;
    for (const Model& m : models_) suited += m.users(modelMask_) >> kind & 1u;
    if (!suited) return -1;
    std::uint32_t pick = citizen % suited;
    for (std::size_t i = 0; i < models_.size(); ++i)
        if (models_[i].users(modelMask_) >> kind & 1u && pick-- == 0) return static_cast<int>(i);
    return -1;
}

void Pedestrians::setIdle(std::uint16_t walkKind, std::uint16_t idleKind, std::uint16_t frames, float seconds) {
    for (auto& model : models_) if (model.kind == walkKind) {
        model.idleKind = idleKind; model.idleFrames = frames; model.idleSeconds = seconds;
    }
}

Agent Pedestrians::standing(std::uint32_t citizen, std::uint8_t kind, Vec3 position, float yaw, double seconds) const {
    Agent a;
    const auto& model = models_[static_cast<std::size_t>(std::max(0, modelOf(citizen, kind)))];
    a.kind = model.idleFrames ? model.idleKind : model.kind;
    if (model.idleFrames) {
        // A per-citizen offset keeps the crowd out of step. Use simulation
        // time so pausing and saved games retain the same waiting pose.
        Random phase(citizen + 0x83a51u);
        const double at = std::fmod(std::max(0.0, seconds) / std::max(0.1f, model.idleSeconds) + phase.unit(), 1.0);
        a.frame = static_cast<std::uint16_t>(std::min(static_cast<unsigned>(at * model.idleFrames), static_cast<unsigned>(model.idleFrames - 1)));
    }
    a.position = position;
    a.yaw = yaw;
    return a;
}

Agent Pedestrians::walking(std::uint32_t citizen, std::uint8_t kind, Vec3 position, float yaw, float walked) const {
    const Model& m = models_[static_cast<std::size_t>(std::max(0, modelOf(citizen, kind)))];
    Agent a;
    a.kind = m.kind;
    const float stride = std::max(0.1f, m.speed * m.cycleSeconds);
    const float phase = walked / stride - std::floor(walked / stride);
    a.frame = static_cast<std::uint16_t>(std::min<int>(static_cast<int>(phase * static_cast<float>(m.frames)), m.frames - 1));
    a.position = position;
    a.yaw = yaw;
    return a;
}

bool Pedestrians::prepare(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to, Person& p, std::uint32_t& start, std::uint32_t& end) {
    constexpr int kDoor = 14; // cells from the middle of a building to the outside
    const int model = modelOf(citizen, kind);
    const std::int64_t a = pavements_.closest(from, kDoor), b = pavements_.closest(to, kDoor);
    if (model < 0 || a < 0 || b < 0 || a == b || pavements_.apart(static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b))) return false;
    start = static_cast<std::uint32_t>(a);
    end = static_cast<std::uint32_t>(b);
    p.citizen = citizen;
    p.model = static_cast<std::uint16_t>(model);
    p.x = static_cast<int>(start % pavements_.width);
    p.z = static_cast<int>(start / pavements_.width);
    p.side = random_.range(-0.6f, 0.9f);
    p.phase = random_.unit();
    p.position = goal(p);
    return true;
}

bool Pedestrians::depart(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to) {
    Person p;
    std::uint32_t start = 0, end = 0;
    if (!prepare(citizen, kind, from, to, p, start, end)) return false;
    p.path = pavements_.path(start, end);
    if (p.path.empty()) return false;
    p.serial = ++serial_;
    choose(p);
    people_.push_back(std::move(p));
    return true;
}

bool Pedestrians::departSoon(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to) {
    auto job = std::make_unique<Soon>();
    if (!prepare(citizen, kind, from, to, job->person, job->start, job->end)) return false;
    workers_->add(job.get());
    soon_.push_back(std::move(job));
    return true;
}

std::vector<std::pair<Pedestrians::Person,std::uint8_t>> Pedestrians::saveWalks() const {
    std::vector<std::pair<Person,std::uint8_t>> out;
    for(const auto& person:people_) if(person.citizen!=kStroller) out.push_back({person,0});
    // Complete searches without consuming their results or advancing a walker.
    workers_->finish(pavements_.search_);
    for(const auto& job:soon_) {
        auto person=job->person; person.path=job->path;
        out.push_back({std::move(person),1});
    }
    for(const auto citizen:arrivals_) { Person person; person.citizen=citizen; out.push_back({person,2}); }
    return out;
}

bool Pedestrians::restoreWalk(const Person& person,std::uint8_t phase,bool apply) {
    if(phase>2 || person.citizen==kStroller) return false;
    if(phase!=2) {
        if(person.model>=models_.size() || person.x<0 || person.z<0 || person.x>=static_cast<int>(pavements_.width) || person.z>=static_cast<int>(pavements_.depth)) return false;
        if(!person.nativeRoute && !pavements_.cost[static_cast<std::size_t>(person.z)*pavements_.width+static_cast<std::size_t>(person.x)]) return false;
        for(const auto cell:person.path) if(cell>=pavements_.cost.size() || !pavements_.cost[cell]) return false;
    }
    for(const auto& existing:people_) if(existing.citizen==person.citizen) return false;
    for(const auto& job:soon_) if(job->person.citizen==person.citizen) return false;
    if(std::find(arrivals_.begin(),arrivals_.end(),person.citizen)!=arrivals_.end()) return false;
    if(!apply) return true;
    serial_=std::max(serial_,person.serial);
    if(phase==0) people_.push_back(person);
    else if(phase==1) {
        auto job=std::make_unique<Soon>(); job->person=person;
        job->path=person.path; job->person.path.clear(); soon_.push_back(std::move(job));
    } else arrivals_.push_back(person.citizen);
    return true;
}

void Pedestrians::settle() {
    if (soon_.empty()) return;
    workers_->finish(pavements_.search_);
    for (const auto& job : soon_) {
        Person& p = job->person;
        if (job->path.empty()) {
            arrivals_.push_back(p.citizen); // no way: there at once
            continue;
        }
        p.path = std::move(job->path);
        p.serial = ++serial_;
        choose(p);
        people_.push_back(std::move(p));
    }
    soon_.clear();
}

bool Pedestrians::restoreStroller(const Person& person) {
    if(person.citizen!=kStroller || person.model>=models_.size() ||
       (!person.nativeRoute && !pavements_.at(person.x,person.z))) return false;
    people_.push_back(person); serial_=std::max(serial_,person.serial); ++strollers_;
    return true;
}

bool Pedestrians::resumeNativeWalk(std::uint32_t citizen, std::uint16_t model, Vec3 position, float yaw, Vec3 destination,
                                   const std::vector<Vec3>& route) {
    if (model >= models_.size()) return false;
    if (!route.empty()) {
        Person person;
        person.citizen = citizen; person.model = model; person.serial = ++serial_;
        person.position = position; person.yaw = person.heading = yaw; person.phase = random_.unit();
        person.x = std::clamp(static_cast<int>(position.x / pavements_.cellSize), 0, static_cast<int>(pavements_.width) - 1);
        person.z = std::clamp(static_cast<int>(position.z / pavements_.cellSize), 0, static_cast<int>(pavements_.depth) - 1);
        person.nativeRoute = true; person.nativePath = route;
        people_.push_back(std::move(person));
        return true;
    }
    const auto start = pavements_.closest(position, 6), end = pavements_.closest(destination, 14);
    if (start < 0 || end < 0 || pavements_.apart(static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end))) return false;
    Person person;
    person.path = pavements_.path(static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end));
    if (person.path.empty() && start != end) return false;
    person.citizen = citizen; person.model = model; person.serial = ++serial_;
    person.x = static_cast<int>(start % pavements_.width); person.z = static_cast<int>(start / pavements_.width);
    person.position = {position.x, 0, position.z};
    person.yaw = person.heading = yaw; person.phase = random_.unit();
    person.side = random_.range(-0.6f, 0.9f);
    // Lead from the actual recorded position onto the reconstructed pavement.
    if (length(goal(person) - person.position) < 0.3f) choose(person);
    people_.push_back(std::move(person));
    return true;
}

bool Pedestrians::resumeNativeStroller(std::uint16_t model, Vec3 position, float yaw, const std::vector<Vec3>& route) {
    if (!route.empty()) {
        if (!resumeNativeWalk(kStroller, model, position, yaw, {}, route)) return false;
        ++strollers_;
        return true;
    }
    if (model >= models_.size()) return false;
    const auto cell = pavements_.closest(position, 2);
    if (cell < 0) return false;
    Person person;
    person.model = model; person.serial = ++serial_;
    person.x = static_cast<int>(cell % pavements_.width); person.z = static_cast<int>(cell / pavements_.width);
    person.position = {position.x, 0, position.z};
    person.yaw = person.heading = yaw; person.phase = random_.unit();
    person.dx = static_cast<int>(std::round(-std::sin(yaw))); person.dz = static_cast<int>(std::round(-std::cos(yaw)));
    people_.push_back(person); ++strollers_;
    return true;
}

void Pedestrians::resetNativeTraffic() {
    workers_->finish(pavements_.search_);
    soon_.clear();
    arrivals_.clear();
    std::erase_if(people_, [](const auto& person) { return person.citizen != kStroller; });
}

void Pedestrians::setStrollers(std::size_t count) {
    if (models_.empty() || cells_.empty()) return;
    std::erase_if(people_, [&](const Person& p) { return p.citizen == kStroller && strollers_ > count && strollers_--; });
    std::vector<std::uint16_t> looks;
    for (std::size_t i = 0; i < models_.size(); ++i)
        if (models_[i].users(modelMask_)) looks.push_back(static_cast<std::uint16_t>(i));
    if (looks.empty()) return;
    for (; strollers_ < count; ++strollers_) {
        const float pick = random_.unit() * cumulative_.back();
        const auto i = std::min<std::size_t>(static_cast<std::size_t>(std::upper_bound(cumulative_.begin(), cumulative_.end(), pick) - cumulative_.begin()), cells_.size() - 1);
        Person p;
        p.serial = ++serial_;
        p.model = looks[random_.below(static_cast<std::uint32_t>(looks.size()))];
        p.x = static_cast<int>(cells_[i] % pavements_.width);
        p.z = static_cast<int>(cells_[i] / pavements_.width);
        p.side = random_.range(0.1f, 1.1f);
        p.phase = random_.unit();
        p.position = goal(p);
        choose(p);
        people_.push_back(p);
    }
}

void Pedestrians::choose(Person& p) {
    if (p.citizen != kStroller) {
        if (p.path.empty()) return;
        const std::uint32_t cell = p.path.back();
        p.path.pop_back();
        const int x = static_cast<int>(cell % pavements_.width), z = static_cast<int>(cell / pavements_.width);
        p.dx = x - p.x;
        p.dz = z - p.z;
        p.x = x;
        p.z = z;
        return;
    }
    // Straight on when possible, rarely back.
    float weights[8], total = 0;
    constexpr int kSteps[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};
    for (int i = 0; i < 8; ++i) {
        const int dx = kSteps[i][0], dz = kSteps[i][1];
        bool open = pavements_.at(p.x + dx, p.z + dz);
        // A diagonal step must not cut a corner over the roadway.
        if (open && dx && dz) open = pavements_.at(p.x + dx, p.z) || pavements_.at(p.x, p.z + dz);
        const int along = dx * p.dx + dz * p.dz;
        const bool same = dx == p.dx && dz == p.dz;
        weights[i] = !open ? 0 : same ? 30.0f : along > 0 ? (dx && dz ? 0.5f : 2.0f) : along == 0 ? 1.0f : 0.005f;
        total += weights[i];
    }
    if (total <= 0) return; // isolated cell: stay
    float pick = random_.unit() * total;
    int chosen = 0;
    for (int i = 0; i < 8; ++i) {
        if (weights[i] <= 0) continue;
        chosen = i;
        pick -= weights[i];
        if (pick < 0) break;
    }
    p.dx = kSteps[chosen][0];
    p.dz = kSteps[chosen][1];
    p.x += p.dx;
    p.z += p.dz;
}

void Pedestrians::step(float seconds, const std::function<bool(Vec3)>& danger) {
    settle();
    constexpr float kPatience = 20; // seconds at the kerb
    const auto roadway = [&](int x, int z) {
        const std::uint8_t c = pavements_.cost[static_cast<std::size_t>(z) * pavements_.width + static_cast<std::size_t>(x)];
        return c == Pavements::kJunction || c == Pavements::kRoadway;
    };
    std::erase_if(people_, [&](const Person& p) {
        if (p.citizen == kStroller) return false;
        // A visible walk ends at its destination, never at a clock deadline.
        if (!p.path.empty() || !p.nativePath.empty() || length(goal(p) - p.position) > 0.3f) return false;
        arrivals_.push_back(p.citizen);
        return true;
    });
    const auto walk = [&](Person& p, const Model& m) {
        const float move = m.speed * seconds;
        const Vec3 aim = goal(p), way = aim - p.position;
        const float remaining = length(way);
        if (remaining < 1e-4f) return;
        p.position = p.position + way * (std::min(move, remaining) / remaining);
        // Walking straight to the same goal, the heading stays the same.
        if (aim.x != p.aimX || aim.z != p.aimZ) {
            p.heading = std::atan2(-way.x, -way.z);
            p.aimX = aim.x;
            p.aimZ = aim.z;
        }
        float turn = p.heading - p.yaw;
        turn -= 2 * kPi * std::round(turn / (2 * kPi));
        p.yaw += turn * std::min(1.0f, seconds * 6);
        p.phase += seconds / m.cycleSeconds;
        p.phase -= std::floor(p.phase);
    };
    // Most only walk on towards the same point: on all the cores. Those who
    // reach it look at the traffic and choose, one after another.
    reached_.assign(people_.size(), 0);
    for (auto& p : people_) {
        if (!p.nativeRoute) continue;
        const auto& m = models_[p.model];
        p.age += seconds;
        float budget = m.speed * seconds;
        while (!p.nativePath.empty()) {
            const Vec3 target = p.nativePath.back();
            const auto onRoad = [&](Vec3 at) {
                const int x = static_cast<int>(std::floor(at.x / pavements_.cellSize));
                const int z = static_cast<int>(std::floor(at.z / pavements_.cellSize));
                return x >= 0 && z >= 0 && x < static_cast<int>(pavements_.width) && z < static_cast<int>(pavements_.depth) && roadway(x,z);
            };
            if (danger && p.waited < kPatience && !onRoad(p.position) && onRoad(target) && danger(target)) {
                p.waited += seconds;
                break;
            }
            p.waited = 0;
            const Vec3 delta = target - p.position;
            const float distance = length(delta);
            if (distance > 1e-4f) {
                if (budget <= 0) break;
                const float used = std::min(distance, budget);
                p.position = p.position + delta * (used / distance);
                budget -= used;
                p.heading = std::atan2(-delta.x, -delta.z);
                float turn = p.heading - p.yaw;
                turn -= 2 * kPi * std::round(turn / (2 * kPi));
                p.yaw += turn * std::min(1.0f, seconds * 6);
                p.phase += used / std::max(0.01f, m.speed) / m.cycleSeconds;
                p.phase -= std::floor(p.phase);
                if (used < distance) break;
            }
            p.position = p.nativePath.back();
            p.nativePath.pop_back();
        }
    }
    parallelFor(people_.size(), 1024, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            Person& p = people_[i];
            const Model& m = models_[p.model];
            if (p.nativeRoute) continue;
            p.age += seconds;
            if (length(goal(p) - p.position) <= std::max(m.speed * seconds, 0.05f)) reached_[i] = 1;
            else walk(p, m);
        }
    });
    for (std::size_t i = 0; i < people_.size(); ++i) {
        auto& person = people_[i];
        if (person.nativeRoute && person.nativePath.empty() && person.citizen == kStroller) {
            const auto cell = pavements_.closest(person.position, 6);
            if (cell >= 0) {
                person.x = static_cast<int>(cell % pavements_.width); person.z = static_cast<int>(cell / pavements_.width);
                person.position.y = 0; person.nativeRoute = false;
                person.dx = static_cast<int>(std::round(-std::sin(person.yaw)));
                person.dz = static_cast<int>(std::round(-std::cos(person.yaw)));
            }
        }
        if (!reached_[i]) continue;
        Person& p = people_[i];
        if (danger && !p.path.empty() && p.waited < kPatience && !roadway(p.x, p.z)) {
            const std::uint32_t next = p.path.back();
            const int x = static_cast<int>(next % pavements_.width), z = static_cast<int>(next / pavements_.width);
            if (roadway(x, z) && danger({(static_cast<float>(x) + 0.5f) * pavements_.cellSize, 0, (static_cast<float>(z) + 0.5f) * pavements_.cellSize})) {
                p.waited += seconds;
                continue;
            }
        }
        p.waited = 0;
        choose(p);
        if (length(goal(p) - p.position) < 0.05f) continue; // nowhere to go
        walk(p, models_[p.model]);
    }
}

Agent Pedestrians::agent(const Person& p) const {
    const Model& m = models_[p.model];
    Agent a;
    a.kind = m.kind;
    a.frame = static_cast<std::uint16_t>(std::min<int>(static_cast<int>(p.phase * static_cast<float>(m.frames)), m.frames - 1));
    a.position = p.position;
    a.yaw = p.yaw;
    return a;
}

} // namespace ocim
