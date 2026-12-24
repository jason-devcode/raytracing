#include "city_traffic.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace {
constexpr float kRange = 300.0f, kSide = 230.0f; // hasta dónde hay coches: a lo largo de su calle, y a los lados
constexpr float kCycle = 44.0f;
float laneOffset(int lanes, int lane) { return lanes == 1 ? 1.65f : 1.75f + 3.3f * float(lane); }
} // namespace

SignalColor CityTraffic::signal(int i, int j, bool avenue, float time) {
    // Los de una misma avenida van un poco escalonados: onda verde.
    float t = time + float(hashU(uint32_t(i + 31)) % 44u) + 6.0f * float(j);
    t = std::fmod(std::fmod(t, kCycle) + kCycle, kCycle);
    if (!avenue) t = std::fmod(t + kCycle - 24.0f, kCycle);
    const float green = avenue ? 19.5f : 15.5f;
    return t < green ? SignalColor::Green : t < green + 3.0f ? SignalColor::Yellow : SignalColor::Red;
}

CityTraffic::Car CityTraffic::make(const CityCatalog& cat) {
    Car c;
    c.seed = hashU(++dice);
    c.mould = hash01(c.seed + 77) < 0.035f && !cat.of(CityKind::Bus).empty() ? cat.of(CityKind::Bus)[0] : cat.pick(CityKind::Car, c.seed);
    if (c.mould < 0) return c;
    const CityMould& m = cat.moulds[size_t(c.mould)];
    c.color = cityCarColor(c.seed * 7 + 3);
    c.half = 0.5f * (m.hi.z - m.lo.z);
    c.want = 10.5f + 4.5f * hash01(c.seed + 5);
    c.v = c.want;
    return c;
}

void CityTraffic::place(Car& c, const Vec3& p, const Vec3& dir) {
    c.pos = p;
    c.dir = dir;
    if (c.placed) std::memcpy(c.before, c.now, sizeof(Xform));
    const Xform m = {{dir.z, 0, dir.x, p.x}, {0, 1, 0, p.y}, {-dir.x, 0, dir.z, p.z}};
    std::memcpy(c.now, m, sizeof(Xform));
    if (!c.placed) std::memcpy(c.before, m, sizeof(Xform));
    c.placed = true;
}

void CityTraffic::update(const CityPlan& plan, const CityCatalog& cat, const Vec3& cam, float time, float dt, float density) {
    dt = std::clamp(dt, 0.0f, 0.1f);
    for (auto& [k, l] : lanes) l.used = false;
    if (density > 0.01f) {
        for (int i = plan.avenueAt(cam.x + kSide); i <= plan.avenueAt(cam.x - kSide); ++i)
            for (int dir = -1; dir <= 1; dir += 2)
                for (int l = 0; l < plan.avenueLanes(i); ++l) lanes[{true, i, dir, l}].used = true;
        for (int j = plan.streetAt(cam.z - kSide); j <= plan.streetAt(cam.z + kSide); ++j)
            for (int dir = -1; dir <= 1; dir += 2)
                for (int l = 0; l < plan.streetLanes(j); ++l) lanes[{false, j, dir, l}].used = true;
    }
    for (auto it = lanes.begin(); it != lanes.end();) it = it->second.used ? std::next(it) : lanes.erase(it);

    // Dónde está y hacia dónde va el metro s de un carril (s crece en el sentido de la marcha).
    const auto pointAt = [&](const LaneKey& k, float s) {
        const float d = float(k.dir);
        return k.avenue ? Vec3(plan.avenueX(k.index) - d * laneOffset(plan.avenueLanes(k.index), k.lane), 0, d * s)
                        : Vec3(d * s, 0, plan.streetZ(k.index) + d * laneOffset(plan.streetLanes(k.index), k.lane));
    };
    const auto headingOf = [](const LaneKey& k) { return k.avenue ? Vec3(0, 0, float(k.dir)) : Vec3(float(k.dir), 0, 0); };

    // Cruces sin semáforo: los de la calle esperan mientras venga alguien por la avenida.
    std::set<std::pair<int, int>> busy;
    for (const auto& [key, lane] : lanes)
        if (key.avenue)
            for (const Car& c : lane.cars) {
                const float z = float(key.dir) * c.s;
                for (int j = plan.streetAt(z) - 1; j <= plan.streetAt(z) + 1; ++j) {
                    const float ahead = float(key.dir) * plan.streetZ(j) - c.s; // lo que le falta para llegar
                    if (ahead < 34 && ahead > -8) busy.insert({key.index, j});
                }
            }
    for (auto& [key, lane] : lanes) {
        const float d = float(key.dir), centre = d * (key.avenue ? cam.z : cam.x);
        const float lo = centre - kRange;
        float hi = centre + kRange;
        const float shore = plan.avenueX(0); // las calles acaban en el paseo marítimo
        if (!key.avenue && key.dir > 0) hi = std::min(hi, shore - plan.avenueHalf(0) - 8.0f);
        const float from = !key.avenue && key.dir < 0 ? std::max(lo, -shore + 12.0f) : lo;
        eraseIf(lane.cars, [&](const Car& c) { return c.s < from - 30 || c.s > hi + (hi < centre + kRange ? 7.0f : 30.0f); });
        const auto nextGap = [&] { return (14.0f + 60.0f * hash01(hashU(++dice))) / density + 8.0f; };
        if (lane.cars.empty()) { // recién abierto: se llena entero
            for (float s = hi - 40.0f * hash01(hashU(++dice)); s > from; s -= nextGap()) {
                Car c = make(cat);
                if (c.mould < 0) return;
                // En un cruce no se aparece.
                const int near = key.avenue ? plan.streetAt(d * s) : plan.avenueAt(d * s);
                const float x = key.avenue ? plan.streetZ(near) : plan.avenueX(near);
                if (std::fabs(d * s - x) < 20) continue;
                c.s = s;
                lane.cars.push_back(c);
            }
        } else if (from == lo && lane.cars.back().s > lo + lane.gap) {
            Car c = make(cat);
            c.s = lo;
            c.v = std::min(c.v, lane.cars.back().v + 2);
            lane.cars.push_back(c);
            lane.gap = nextGap();
        }
        // El cruce que tiene delante cada uno: los carriles se recorren en orden.
        for (size_t n = 0; n < lane.cars.size(); ++n) {
            Car& c = lane.cars[n];
            const float x = d * c.s;
            const auto crossing = [&](int k) { return key.avenue ? plan.streetZ(k) : plan.avenueX(k); };
            const auto halfOf = [&](int k) { return key.avenue ? plan.streetHalf(k) : plan.avenueHalf(k); };
            int k = key.avenue ? plan.streetAt(x) : plan.avenueAt(x);
            const int step = key.avenue ? key.dir : -key.dir; // el índice de las avenidas crece hacia -x
            const auto stopOf = [&](int q) { return d * crossing(q) - halfOf(q) - 6.9f; };
            if (stopOf(k) - c.half < c.s - 0.8f) k += step; // ese ya lo ha pasado
            const float stop = stopOf(k) - c.half - 0.3f, left = stop - c.s;
            const bool exists = key.avenue || k >= 0;
            const int i = key.avenue ? key.index : k, j = key.avenue ? k : key.index;
            // Al final de la calle no hay más remedio que torcer.
            const bool mustTurn = !key.avenue && key.dir > 0 && k == 0;
            const bool outer = key.lane == (key.avenue ? plan.avenueLanes(key.index) : plan.streetLanes(key.index)) - 1;
            const bool wants = mustTurn || (outer && !(key.avenue && key.index == 0 && key.dir < 0) && hash01(c.seed + uint32_t(k + 999) * 31u) < 0.16f);

            const float a = 1.5f, b = 2.6f;
            float accel = a * (1 - std::pow(c.v / c.want, 4.0f));
            const auto follow = [&](float gap, float ahead) {
                const float wish = 2.2f + std::max(0.0f, c.v * 1.25f + c.v * (c.v - ahead) / (2 * std::sqrt(a * b)));
                accel = std::min(accel, a * (1 - std::pow(c.v / c.want, 4.0f) - (wish / std::max(gap, 0.3f)) * (wish / std::max(gap, 0.3f))));
            };
            if (n > 0) follow(lane.cars[n - 1].s - lane.cars[n - 1].half - c.s - c.half, lane.cars[n - 1].v);
            if (exists && left > -0.6f && left < 90) {
                const SignalColor color = plan.signalized(i, j) ? signal(i, j, key.avenue, time) : key.avenue ? SignalColor::Green
                                          : c.v > 1.2f && left > 0.8f || busy.count({i, j}) ? SignalColor::Red : SignalColor::Green;
                bool halt = color == SignalColor::Red || (color == SignalColor::Yellow && left > c.v * c.v / (2 * 3.2f));
                if (wants && !halt) {
                    // Torcer a la derecha: más despacio, y sólo si hay sitio donde se entra.
                    if (left < 28) follow(left + 9.0f, 4.2f);
                    const int ndir = key.avenue ? -key.dir : key.dir; // (derecha: de +z a -x, de -x a -z...)
                    LaneKey to{!key.avenue, key.avenue ? k : k, ndir, 0};
                    to.lane = (to.avenue ? plan.avenueLanes(to.index) : plan.streetLanes(to.index)) - 1;
                    const auto it = lanes.find(to);
                    if (left < 2.0f && it != lanes.end()) {
                        const Vec3 p0 = pointAt(key, c.s), h0 = headingOf(key), h1 = headingOf(to);
                        const float across = to.avenue ? plan.streetHalf(j) : plan.avenueHalf(i);
                        const float s2 = (to.avenue ? h1.z * plan.streetZ(j) : h1.x * plan.avenueX(i)) + across + 2.5f;
                        bool room = true;
                        for (const Car& o : it->second.cars) room &= std::fabs(o.s - s2) > 11.0f;
                        for (const Turning& t : turning) room &= t.to < to || to < t.to;
                        if (room) {
                            Turning t{c, to};
                            t.car.p0 = p0;
                            t.car.p2 = pointAt(to, s2);
                            t.car.p1 = key.avenue ? Vec3(p0.x, 0, t.car.p2.z) : Vec3(t.car.p2.x, 0, p0.z);
                            t.car.turnAt = 0;
                            t.car.turnLength = 0.55f * (length(t.car.p1 - p0) + length(t.car.p2 - t.car.p1)) + 0.45f * length(t.car.p2 - p0);
                            t.car.s = s2;
                            t.car.v = std::clamp(c.v, 2.0f, 5.5f);
                            turning.push_back(t);
                            c.mould = -1; // se va de este carril
                            (void)h0;
                            continue;
                        }
                        halt = true;
                    }
                }
                if (halt) follow(left + 1.9f, 0);
            }
            accel = std::clamp(accel, -7.0f, a);
            c.braking = accel < -0.7f || c.v < 0.3f;
            c.v = std::max(0.0f, c.v + accel * dt);
            c.s += c.v * dt;
            place(c, pointAt(key, c.s), headingOf(key));
        }
        eraseIf(lane.cars, [](const Car& c) { return c.mould < 0; });
    }
    // Los que están torciendo.
    for (Turning& t : turning) {
        Car& c = t.car;
        c.v += std::clamp(5.2f - c.v, -3.0f, 1.2f) * dt;
        c.turnAt = std::min(1.0f, c.turnAt + c.v * dt / std::max(c.turnLength, 1.0f));
        const float u = c.turnAt, w = 1 - u;
        c.braking = u < 0.3f;
        place(c, c.p0 * (w * w) + c.p1 * (2 * w * u) + c.p2 * (u * u), normalize((c.p1 - c.p0) * w + (c.p2 - c.p1) * u));
    }
    eraseIf(turning, [&](Turning& t) {
        const auto it = lanes.find(t.to);
        if (it == lanes.end()) return true;
        if (t.car.turnAt < 1) return false;
        auto& cars = it->second.cars;
        cars.insert(std::find_if(cars.begin(), cars.end(), [&](const Car& o) { return o.s < t.car.s; }), t.car);
        return true;
    });
    list.clear();
    for (const auto& [key, lane] : lanes)
        for (const Car& c : lane.cars) if (c.placed) list.push_back(&c);
    for (const Turning& t : turning) if (t.car.placed) list.push_back(&t.car);
}
