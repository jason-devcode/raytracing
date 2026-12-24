#include "city_layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kKerb = 0.15f; // lo que sube la acera

struct Dice {
    uint32_t s;
    float operator()() { return hash01(s++); }
    float operator()(float a, float b) { return a + (b - a) * (*this)(); }
    int pick(int n) { return std::min(int((*this)() * float(n)), n - 1); }
    bool chance(float p) { return (*this)() < p; }
    uint32_t bits() { return hashU(s++ ^ 0x5bd1e995u); }
};
uint32_t mix(uint32_t a, uint32_t b, uint32_t c) { return hashU(a * 73856093u ^ hashU(b * 19349663u ^ hashU(c * 83492791u + 11u))); }

// Colores que se repiten en la costa: pastel para los hoteles, tierras y blancos rotos para los pisos.
const Vec3 kPastel[] = {{0.68f, 0.49f, 0.45f}, {0.50f, 0.62f, 0.58f}, {0.72f, 0.63f, 0.47f}, {0.53f, 0.60f, 0.66f}, {0.70f, 0.68f, 0.63f}, {0.68f, 0.53f, 0.40f},
                        {0.58f, 0.63f, 0.51f}, {0.70f, 0.67f, 0.60f}, {0.72f, 0.59f, 0.54f}, {0.73f, 0.72f, 0.68f}};
const Vec3 kMuted[] = {{0.72f, 0.66f, 0.56f}, {0.78f, 0.75f, 0.68f}, {0.60f, 0.52f, 0.44f}, {0.66f, 0.67f, 0.66f}, {0.74f, 0.62f, 0.50f}, {0.82f, 0.80f, 0.76f}, {0.56f, 0.60f, 0.60f}};
const Vec3 kAwning[] = {{0.62f, 0.10f, 0.09f}, {0.08f, 0.28f, 0.32f}, {0.12f, 0.20f, 0.42f}, {0.72f, 0.70f, 0.64f}, {0.70f, 0.38f, 0.08f}};
// Los coches de una calle cualquiera: sobre todo blancos, negros y grises.
const Vec3 kCars[] = {{0.62f, 0.62f, 0.61f}, {0.70f, 0.69f, 0.66f}, {0.010f, 0.010f, 0.011f}, {0.012f, 0.012f, 0.014f}, {0.085f, 0.088f, 0.092f}, {0.34f, 0.35f, 0.36f}, {0.20f, 0.21f, 0.22f},
                      {0.30f, 0.010f, 0.010f}, {0.16f, 0.006f, 0.010f}, {0.012f, 0.035f, 0.13f}, {0.03f, 0.10f, 0.22f}, {0.022f, 0.045f, 0.030f}, {0.25f, 0.20f, 0.13f}, {0.10f, 0.055f, 0.030f}, {0.55f, 0.20f, 0.015f}};

} // namespace

Vec3 cityCarColor(uint32_t seed) { return kCars[hashU(seed) % std::size(kCars)]; }

static Vec3 cityBright(uint32_t seed) {
    const Vec3 c[] = {{0.55f, 0.03f, 0.02f}, {0.03f, 0.10f, 0.40f}, {0.62f, 0.40f, 0.02f}, {0.02f, 0.22f, 0.12f}, {0.55f, 0.55f, 0.54f}, {0.04f, 0.04f, 0.045f}, {0.05f, 0.30f, 0.36f}};
    return c[hashU(seed) % std::size(c)];
}

CityPlan::CityPlan(const CityLook& look) : cfg(look) {
    const uint32_t s = uint32_t(cfg.seed);
    avenue.resize(kAvenues + 1);
    street.resize(kStreets + 1);
    avenue[0] = 0;
    for (int i = 1; i <= kAvenues; ++i) avenue[size_t(i)] = avenue[size_t(i - 1)] - avenueHalf(i - 1) - avenueHalf(i) - (60.0f + 28.0f * hash01(mix(s, uint32_t(i), 1)));
    const int mid = kStreets / 2;
    street[size_t(mid)] = 0;
    for (int k = 1; k <= mid; ++k) {
        for (int dir = -1; dir <= 1; dir += 2) {
            const int j = dir * k, p = j - dir;
            street[size_t(mid + j)] = street[size_t(mid + p)] + float(dir) * (streetHalf(p) + streetHalf(j) + 78.0f + 46.0f * hash01(mix(s, uint32_t(j + 5000), 2)));
        }
    }
}

int CityPlan::avenueAt(float x) const {
    int best = 0;
    for (int i = 1; i <= kAvenues; ++i)
        if (std::fabs(avenue[size_t(i)] - x) < std::fabs(avenue[size_t(best)] - x)) best = i;
    return best;
}
int CityPlan::streetAt(float z) const {
    const auto it = std::lower_bound(street.begin(), street.end(), z);
    int k = int(it - street.begin());
    if (k > 0 && (k == int(street.size()) || z - street[size_t(k - 1)] < street[size_t(k)] - z)) --k;
    return k - kStreets / 2;
}

// El centro está unas manzanas hacia dentro, y hay otro más pequeño cada tantas calles: el perfil de la ciudad sube y
// baja a lo largo de la costa.
float CityPlan::density(int i, int j) const {
    const float period = 19.0f, m = std::fmod(std::fmod(float(j) - 7.0f, period) + period * 1.5f, period) - period * 0.5f;
    const float d = std::exp(-0.5f * (float(i) - 6.5f) * (float(i) - 6.5f) / 9.0f) * std::exp(-0.5f * m * m / 11.0f);
    return std::clamp(d * 1.15f * cfg.height + 0.12f * (hash01(mix(uint32_t(cfg.seed), uint32_t(i * 512 + j + 9000), 3)) - 0.5f), 0.0f, 1.0f);
}

Zone CityPlan::zone(int i, int j) const {
    const float h = hash01(mix(uint32_t(cfg.seed), uint32_t(i * 777 + j + 20000), 4));
    if (i > 0 && h < 0.07f) return Zone::Park;
    const float d = density(i, j);
    if (d > 0.45f) return Zone::Downtown;
    const int k = ((j % 19) + 19) % 19;
    if (i <= 1 && k >= 9 && k <= 14) return Zone::Condo; // el tramo de costa de las torres
    if (i == 0 || (i == 1 && h < 0.6f)) return Zone::Deco;
    if (i >= 3 && h > (i > 7 ? 0.25f : 0.50f)) return Zone::Quiet;
    return Zone::Mixed;
}

bool CityPlan::signalized(int i, int j) const {
    if (i > 0 && avenueLanes(i) == 1 && streetLanes(j) == 1) {
        int quiet = 0;
        for (int a = i - 1; a <= i; ++a) for (int b = j - 1; b <= j; ++b) quiet += zone(std::max(a, 0), b) == Zone::Quiet || zone(std::max(a, 0), b) == Zone::Mixed;
        return quiet < 2;
    }
    return true;
}

// ---------------------------------------------------------------- una manzana

namespace {

// A qué se pega cada cosa.
enum class Anchor { Kerb, Alley };
// Hacia dónde mira: a la calzada, a los edificios, o a donde caiga.
enum class Facing { Road, Houses, Any };

// Una regla: "un banco cada 24 metros junto al bordillo, a metro y medio, de espaldas a la calle, si cabe". El orden
// de la tabla es el de prioridad: lo que va antes ocupa su sitio y lo que va después se adapta.
struct Rule {
    CityKind kind;
    Anchor anchor;
    Facing facing;
    float every, jitter; // metros entre uno y otro, y cuánto se desvían
    float offset;        // desde el bordillo hacia dentro
    float clear;         // radio que tiene que quedar libre
    float chance;
    float lo, hi;        // escala
    unsigned zones;      // en qué barrios (bits de Zone)
    int family;          // 0 siempre, 1 vegetación, 2 mobiliario: multiplican su densidad
};
constexpr unsigned bit(Zone z) { return 1u << unsigned(z); }
constexpr unsigned kCoast = bit(Zone::Deco) | bit(Zone::Condo), kCity = bit(Zone::Mixed) | bit(Zone::Downtown), kAll = 63;

const Rule kRules[] = {
    {CityKind::BusStop, Anchor::Kerb, Facing::Road, 120, 20, 2.0f, 2.6f, 0.45f, 1, 1, kAll & ~bit(Zone::Quiet), 2},
    {CityKind::Lamp, Anchor::Kerb, Facing::Road, 31, 0.6f, 0.65f, 0.7f, 1, 1, 1, kAll, 0},
    {CityKind::Hydrant, Anchor::Kerb, Facing::Road, 88, 12, 0.60f, 0.7f, 0.85f, 1, 1, kAll, 2},
    {CityKind::Palm, Anchor::Kerb, Facing::Any, 10.5f, 1.4f, 1.15f, 0.9f, 0.92f, 0.85f, 1.15f, kCoast | bit(Zone::Park), 1},
    {CityKind::Palm, Anchor::Kerb, Facing::Any, 19, 3.0f, 1.15f, 0.9f, 0.70f, 0.8f, 1.05f, kCity, 1},
    {CityKind::Tree, Anchor::Kerb, Facing::Any, 11, 2.5f, 1.3f, 1.0f, 0.85f, 0.75f, 1.1f, kCity, 1},
    {CityKind::Bench, Anchor::Kerb, Facing::Houses, 27, 7, 1.35f, 1.2f, 0.60f, 1, 1, kAll & ~bit(Zone::Quiet), 2},
    {CityKind::OldBin, Anchor::Kerb, Facing::Any, 34, 9, 1.0f, 0.5f, 0.55f, 0.95f, 1.05f, kAll, 2},
    {CityKind::Cabinet, Anchor::Kerb, Facing::Houses, 70, 22, 0.85f, 0.6f, 0.60f, 1, 1.1f, kAll, 2},
    {CityKind::Meter, Anchor::Kerb, Facing::Road, 6.4f, 0.4f, 0.45f, 0.35f, 0.62f, 1, 1, bit(Zone::Deco) | bit(Zone::Mixed) | bit(Zone::Downtown), 2},
    {CityKind::SignPost, Anchor::Kerb, Facing::Road, 23, 6, 0.42f, 0.4f, 0.75f, 0.95f, 1.05f, kAll, 2},
    {CityKind::NewsBox, Anchor::Kerb, Facing::Houses, 46, 14, 0.85f, 0.5f, 0.65f, 1, 1, kAll & ~bit(Zone::Quiet), 2},
    {CityKind::NewsBox, Anchor::Kerb, Facing::Houses, 46, 14, 0.85f, 0.5f, 0.45f, 1, 1, kCity, 2},
    {CityKind::MailBox, Anchor::Kerb, Facing::Houses, 95, 25, 0.80f, 0.6f, 0.7f, 1, 1, kAll, 2},
    {CityKind::BikeRack, Anchor::Kerb, Facing::Road, 62, 18, 1.3f, 1.3f, 0.55f, 1, 1, kAll & ~bit(Zone::Quiet), 2},
    {CityKind::Vending, Anchor::Kerb, Facing::Road, 85, 30, 3.7f, 0.8f, 0.5f, 1, 1, bit(Zone::Mixed) | bit(Zone::Deco), 2},
    {CityKind::FoodCart, Anchor::Kerb, Facing::Road, 130, 45, 2.3f, 1.5f, 0.45f, 1, 1, bit(Zone::Mixed) | kCoast | bit(Zone::Downtown), 2},
    {CityKind::RoadWorks, Anchor::Kerb, Facing::Any, 190, 70, 1.6f, 1.8f, 0.4f, 1, 1, kCity, 2},
    {CityKind::Moto, Anchor::Kerb, Facing::Road, 70, 25, 1.55f, 1.1f, 0.45f, 1, 1, kAll, 2},
    {CityKind::Planter, Anchor::Kerb, Facing::Road, 21, 6, 1.25f, 0.8f, 0.45f, 0.85f, 1.15f, kCoast | bit(Zone::Downtown), 1},
    {CityKind::ABoard, Anchor::Kerb, Facing::Any, 27, 9, 2.4f, 0.6f, 0.45f, 0.95f, 1.1f, bit(Zone::Deco) | bit(Zone::Mixed), 2},
    {CityKind::Cone, Anchor::Kerb, Facing::Any, 60, 28, 0.5f, 0.3f, 0.35f, 1, 1, kCity, 2},
    {CityKind::Bag, Anchor::Kerb, Facing::Any, 48, 20, 0.6f, 0.4f, 0.40f, 0.9f, 1.2f, kCity, 2},
    {CityKind::Carton, Anchor::Kerb, Facing::Any, 66, 25, 0.75f, 0.4f, 0.35f, 0.9f, 1.2f, kCity, 2},
    {CityKind::Flowers, Anchor::Kerb, Facing::Any, 12, 4, 1.15f, 0.9f, 0.40f, 0.7f, 1.1f, kCoast, 1},
    {CityKind::Bag, Anchor::Alley, Facing::Any, 7, 3, 0.45f, 0.35f, 0.40f, 0.85f, 1.2f, kAll & ~bit(Zone::Park), 2},
    {CityKind::Carton, Anchor::Alley, Facing::Any, 9, 4, 0.55f, 0.4f, 0.40f, 0.9f, 1.4f, kAll & ~bit(Zone::Park), 2},
    {CityKind::Dumpster, Anchor::Alley, Facing::Any, 19, 5, 0.95f, 1.1f, 0.8f, 1, 1, kAll & ~bit(Zone::Park), 2},
    {CityKind::Weed, Anchor::Alley, Facing::Any, 2.2f, 1.0f, 0.15f, 0.05f, 0.7f, 1.0f, 2.6f, kAll & ~bit(Zone::Park), 1},
    {CityKind::OldBin, Anchor::Alley, Facing::Any, 12, 4, 0.50f, 0.5f, 0.70f, 1, 1.1f, kAll & ~bit(Zone::Park), 2},
};

struct Maker {
    static uint32_t roadSeed(int avenue, int street) { return mix(uint32_t(avenue + 7), uint32_t(street + 900), 77); }
    const CityPlan& plan;
    const CityCatalog& cat;
    CityBlock& out;
    Dice dice;
    struct Taken { float x, z, r; };
    std::vector<Taken> taken; // lo que ya está ocupado

    bool isFree(float x, float z, float r) const {
        for (const Taken& t : taken) {
            const float dx = t.x - x, dz = t.z - z, d = t.r + r;
            if (dx * dx + dz * dz < d * d) return false;
        }
        return true;
    }

    CityItem& put(std::vector<CityItem>& wanted, int mould, const Vec3& at, float yaw, const Vec3& scale, const Vec3& tint) {
        const CityMould& w = cat.moulds[size_t(mould)];
        const float c = std::cos(yaw), s = std::sin(yaw);
        // Lo que también hace falta de lejos va en sus listas.
        std::vector<CityItem>& list = w.kind == CityKind::Lamp || w.kind == CityKind::RoofBox ? out.big : w.kind == CityKind::Palm || w.kind == CityKind::Tree || w.kind == CityKind::FlowerTree ? out.green : wanted;
        CityItem it;
        it.mould = mould;
        it.seed = dice.bits();
        const float r[3][4] = {{c * scale.x, 0, s * scale.z, at.x}, {0, scale.y, 0, at.y}, {-s * scale.x, 0, c * scale.z, at.z}};
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 4; ++b) it.m[a][b] = r[a][b];
        const Vec3 mid = (w.lo + w.hi) * 0.5f, half = (w.hi - w.lo) * 0.5f;
        it.center = Vec3(r[0][0] * mid.x + r[0][2] * mid.z + at.x, scale.y * mid.y + at.y, r[2][0] * mid.x + r[2][2] * mid.z + at.z);
        it.radius = length(half * scale);
        it.tint = tint;
        list.push_back(it);
        for (const Vec3& l : w.lamps) {
            const Vec3 p(r[0][0] * l.x + r[0][2] * l.z + at.x, scale.y * l.y + at.y, r[2][0] * l.x + r[2][2] * l.z + at.z);
            out.lamps.push_back({p, w.lampColor, w.lampRadius});
        }
        return list.back();
    }
    void small(CityKind k, const Vec3& at, float yaw, float scale = 1, const Vec3& tint = Vec3(1, 1, 1)) {
        const int m = cat.pick(k, dice.bits());
        if (m >= 0) put(out.small, m, at, yaw, Vec3(scale, scale, scale), tint);
    }
    // Un rectángulo de suelo: la pieza de un metro, estirada.
    void ground(int surface, float x0, float x1, float z0, float z1, float y, int along = 2) {
        if (x1 - x0 < 0.01f || z1 - z0 < 0.01f) return;
        // El shader necesita saber, en la calzada, dónde está su eje: (centro, media anchura, hacia dónde va).
        put(out.big, cat.of(CityKind::Unit)[size_t(surface)], Vec3(0.5f * (x0 + x1), y, 0.5f * (z0 + z1)), 0, Vec3(x1 - x0, 1, z1 - z0),
            surface ? Vec3(1, 1, 1) : along == 2 ? Vec3(0.5f * (x0 + x1), 0.5f * (x1 - x0), 0) : Vec3(0.5f * (z0 + z1), 0.5f * (z1 - z0), 1));
    }

    CityKind leafy() { const float r = dice(); return r < 0.56f ? CityKind::Tree : r < 0.92f || cat.of(CityKind::FlowerTree).empty() ? CityKind::Palm : CityKind::FlowerTree; }
    CityKind shrub() { const float r = dice(); return r < 0.42f && !cat.of(CityKind::Understory).empty() ? CityKind::Understory : r < 0.80f ? CityKind::Bush : CityKind::Flowers; }
    void suburb(float x0, float x1, float z0, float z1);
    void vacant(float front, float side, float z0, float z1, float depth);
    // Una hilera de paneles de valla de a hacia b.
    void fence(CityKind kind, const Vec3& a, const Vec3& b) {
        const float len = length(b - a);
        if (len < 1 || cat.of(kind).empty()) return;
        const Vec3 d = (b - a) / len;
        const float yaw = std::atan2(-d.z, d.x);
        const int m = cat.pick(kind, dice.bits());
        const CityMould& w = cat.moulds[size_t(m)];
        const float step = w.hi.x - w.lo.x;
        const int n = std::max(1, int(len / step + 0.5f));
        for (int k = 0; k < n; ++k) {
            const float s = (float(k) + 0.5f) * len / float(n);
            const int one = kind == CityKind::FencePanel && dice.chance(0.3f) ? cat.pick(kind, dice.bits()) : m;
            const CityMould& q = cat.moulds[size_t(one)];
            put(out.small, one, a + d * s + Vec3(0, dice(-0.03f, 0.01f), 0), yaw + dice(-0.012f, 0.012f), Vec3(len / float(n) / (q.hi.x - q.lo.x) * 1.01f, dice(0.97f, 1.03f), 1), Vec3(1, 1, 1));
        }
    }

    void roof(const CityMould& w, const Vec3& at, float yaw, Zone zone) {
        if (!w.floors) return; // los modelos reales ya traen la suya
        // Lo que hay en una azotea: el casetón de la escalera, máquinas en fila junto al peto, algún depósito.
        const bool flat = w.kind == CityKind::Deco || w.kind == CityKind::Apartment || w.kind == CityKind::Shop;
        if (!flat) return;
        const float c = std::cos(yaw), s = std::sin(yaw), hw = 0.5f * (w.hi.x - w.lo.x), d = -w.lo.z;
        const float y = at.y + (w.kind == CityKind::Deco ? 4.2f + 3.25f * float(w.floors - 1) : w.kind == CityKind::Apartment ? 4.0f + 3.05f * float(w.floors - 1) : 4.3f + 3.3f * float(w.floors - 1));
        const auto world = [&](float lx, float lz) { return Vec3(at.x + c * lx + s * lz, y, at.z - s * lx + c * lz); };
        std::vector<Taken> used;
        const auto place = [&](CityKind k, float lx, float lz, float r, float turn) {
            if (std::fabs(lx) + r > hw - 0.5f || lz + r > -3.2f || lz - r < -d + 0.5f) return;
            for (const Taken& t : used) if ((t.x - lx) * (t.x - lx) + (t.z - lz) * (t.z - lz) < (t.r + r) * (t.r + r)) return;
            used.push_back({lx, lz, r});
            small(k, world(lx, lz), yaw + turn);
        };
        if (w.kind != CityKind::Shop) place(CityKind::RoofBox, dice(-0.4f, 0.4f) * hw, -0.62f * d, 2.6f, dice.chance(0.5f) ? 0 : kPi * 0.5f);
        if (w.kind == CityKind::Apartment && dice.chance(0.35f)) place(CityKind::Tank, dice(-0.6f, 0.6f) * hw, -0.4f * d, 1.5f, 0);
        const int rows = 1 + dice.pick(2);
        for (int k = 0; k < rows; ++k) {
            const float lz = -d + 1.6f + 1.5f * float(k), start = dice(-0.8f, 0.0f) * hw;
            const int n = 2 + dice.pick(5);
            for (int q = 0; q < n; ++q) if (dice.chance(0.85f)) place(CityKind::Aircon, start + 1.35f * float(q), lz, 0.55f, dice.chance(0.9f) ? 0 : kPi);
        }
        if (dice.chance(0.6f)) place(CityKind::Duct, dice(-0.3f, 0.5f) * hw, -0.36f * d, 2.4f, dice.chance(0.5f) ? 0 : kPi * 0.5f);
        if (dice.chance(0.5f)) place(CityKind::Antenna, dice(-0.8f, 0.8f) * hw, -dice(0.3f, 0.8f) * d, 0.4f, dice(0, 3));
        (void)zone;
    }

    CityKind pickBuilding(Zone z, float density) {
        const float r = dice();
        switch (z) {
            case Zone::Deco: return r < 0.80f ? CityKind::Deco : r < 0.93f ? CityKind::Shop : CityKind::Apartment;
            case Zone::Condo: return r < 0.62f ? CityKind::Tower : r < 0.85f ? CityKind::Deco : CityKind::Apartment;
            case Zone::Downtown: return r < 0.35f + 0.5f * density ? CityKind::Office : r < 0.88f ? CityKind::Tower : CityKind::Apartment;
            case Zone::Quiet: return r < 0.82f ? CityKind::House : r < 0.93f ? CityKind::Shop : CityKind::Apartment;
            default: return r < 0.40f ? CityKind::Apartment : r < 0.74f ? CityKind::Shop : r < 0.90f ? CityKind::Deco : r < 0.90f + 0.2f * density ? CityKind::Tower : CityKind::Shop;
        }
    }

    // Una hilera de edificios que da a la línea x = front, mirando hacia side (+1: hacia +x), entre z0 y z1.
    void row(float front, float side, float z0, float z1, float depth, Zone zone, float density) {
        float z = z0;
        int last = -1;
        while (z < z1 - 6) {
            if ((zone == Zone::Mixed) && z > z0 + 4 && z < z1 - 22 && dice.chance(0.13f)) { // un solar
                const float w = dice(13, 20);
                vacant(front, side, z, z + w, depth);
                z += w + 0.5f;
                continue;
            }
            int best = -1;
            CityKind kind = CityKind::Shop;
            for (int tries = 0; tries < 14 && best < 0; ++tries) {
                kind = pickBuilding(zone, density);
                const int m = cat.pick(kind, dice.bits());
                if (m < 0 || m == last) continue;
                const CityMould& w = cat.moulds[size_t(m)];
                if (w.hi.x - w.lo.x <= z1 - z + 0.05f && w.hi.z - w.lo.z <= depth) best = m;
            }
            if (best < 0) { // no cabe nada: el hueco se queda como jardín
                for (float q = z + 1; q < z1 - 1; q += dice(1.6f, 2.6f))
                    small(shrub(), Vec3(front - side * dice(1.0f, 5.0f), kKerb, q), dice(0, 6.28f), dice(0.9f, 1.5f), Vec3(1, 1, 1));
                break;
            }
            last = best;
            const CityMould& w = cat.moulds[size_t(best)];
            const float width = w.hi.x - w.lo.x, setback = kind == CityKind::House ? dice(3.5f, 6.0f) : kind == CityKind::Office || kind == CityKind::Tower ? dice(1.5f, 4.0f) : kind == CityKind::Deco ? 1.0f : 0.05f;
            const bool pastel = kind == CityKind::Deco || kind == CityKind::House || (kind == CityKind::Shop && dice.chance(0.5f));
            const Vec3 tint = pastel ? kPastel[dice.pick(int(std::size(kPastel)))] : kMuted[dice.pick(int(std::size(kMuted)))];
            const Vec3 at(front - side * std::min(setback, std::max(0.0f, depth - (w.hi.z - w.lo.z))), kKerb, z + 0.5f * width);
            const float yaw = side * 0.5f * kPi;
            put(out.big, best, at, yaw, Vec3(1, 1, 1), tint);
            {
                roof(w, at, yaw, zone);
                frontage(kind, front, side, z, width, at.x);
                for (const CityHook& h : w.hooks) {
                    const float c = std::cos(yaw), s = std::sin(yaw);
                    small(h.kind, Vec3(at.x + c * h.at.x + s * h.at.z, at.y + h.at.y, at.z - s * h.at.x + c * h.at.z), yaw + h.yaw, h.scale);
                }
            }
            // Entre un edificio y el siguiente: pegados en las calles de comercio, con un paso verde en la costa.
            const float gap = kind == CityKind::House ? dice(3.0f, 6.0f) : kind == CityKind::Office ? dice(3, 7) : kind == CityKind::Tower ? dice(5, 11) : kind == CityKind::Deco ? dice(1.4f, 3.4f) : dice.chance(0.8f) ? 0.04f : dice(1.5f, 3.0f);
            if (gap > 1.2f)
                for (float k = 1.0f; k < std::min(9.0f, depth - 2); k += dice(1.2f, 2.2f))
                    small(shrub(), Vec3(at.x - side * k, kKerb, z + width + 0.5f * gap + dice(-0.3f, 0.3f)), dice(0, 6.28f), dice(0.8f, 1.3f), Vec3(1, 1, 1));
            z += width + gap;
        }
    }

    // Lo que un edificio pone delante de su puerta.
    void frontage(CityKind kind, float front, float side, float z, float width, float face) {
        if (kind == CityKind::Deco) {
            for (float q = z + 0.8f; q < z + width - 0.8f; q += 1.0f) { // jardineras a los lados de la entrada
                if (std::fabs(q - z - 0.5f * width) < 3.4f || !dice.chance(0.55f)) continue;
                small(dice.chance(0.4f) ? CityKind::Flowers : CityKind::Bush, Vec3(face + side * 0.55f, kKerb, q), dice(0, 6.28f), dice(0.55f, 0.85f), Vec3(1, 1, 1));
            }
            if (dice.chance(0.75f)) // terraza
                for (float q = z + 2; q < z + width - 2; q += dice(1.9f, 2.5f)) {
                    const Vec3 t(face + side * dice(2.0f, 2.5f), kKerb, q);
                    if (!isFree(t.x, t.z, 0.9f)) continue;
                    taken.push_back({t.x, t.z, 0.9f});
                    small(CityKind::Table, t, 0);
                    const int chairs = 2 + dice.pick(2);
                    for (int c = 0; c < chairs; ++c) {
                        const float a = dice(-0.3f, 0.3f) + 2 * kPi * float(c) / float(chairs);
                        chair(t + Vec3(std::sin(a), 0, std::cos(a)) * 0.72f, a + kPi);
                    }
                }
        } else if (kind == CityKind::House) {
            for (float q = z + 0.5f; q < z + width - 0.5f; q += 1.9f)
                if (std::fabs(q - z - 0.5f * width) > 1.6f) small(CityKind::Hedge, Vec3(front - side * 0.5f, kKerb, q), 0.5f * kPi, 1);
            if (dice.chance(0.6f)) small(CityKind::Palm, Vec3(face + side * 2.2f, kKerb, z + dice(0.15f, 0.3f) * width), dice(0, 6), dice(0.6f, 0.9f));
        } else if (kind == CityKind::Tower || kind == CityKind::Office) {
            for (float q = z + 1.5f; q < z + width - 1.5f; q += 5.5f)
                if (std::fabs(q - z - 0.5f * width) > 3) small(kind == CityKind::Tower ? CityKind::Palm : CityKind::Tree, Vec3(face + side * 0.9f, kKerb, q), dice(0, 6), dice(0.55f, 0.8f));
        }
        (void)front;
    }
    void chair(const Vec3& at, float yaw) {
        const int m = cat.pick(CityKind::Chair, dice.bits());
        if (m >= 0) put(out.small, m, at, yaw, Vec3(1, 1, 1), Vec3(1, 1, 1));
    }

    // Aplica las reglas a un lado de la manzana: de a hacia b por el bordillo; in: hacia dentro de la acera.
    void kerbSide(const Vec3& a, const Vec3& b, const Vec3& in, Zone zone, float corner) {
        const Vec3 dir = normalize(b - a);
        const float len = length(b - a), toRoad = std::atan2(-in.x, -in.z);
        const CityLook& look = plan.look();
        for (const Rule& r : kRules) {
            if (r.anchor != Anchor::Kerb || !(r.zones & bit(zone))) continue;
            const float amount = r.family == 1 ? look.vegetation : r.family == 2 ? look.furniture : 1.0f;
            if (amount <= 0.01f) continue;
            const float every = r.every / std::max(0.25f, std::min(amount, 3.0f));
            // El primero, a una distancia al azar de la esquina: dos aceras no empiezan igual.
            for (float s = corner + every * dice(0.15f, 0.85f); s < len - corner; s += every) {
                if (!dice.chance(r.chance * std::min(1.0f, amount * 1.2f))) continue;
                for (int tries = 0; tries < 3; ++tries) {
                    const float at = s + dice(-r.jitter, r.jitter) * (1 + 0.6f * float(tries));
                    if (at < corner || at > len - corner) continue;
                    const Vec3 p = a + dir * at + in * r.offset + Vec3(0, kKerb, 0);
                    if (!isFree(p.x, p.z, r.clear)) continue;
                    taken.push_back({p.x, p.z, r.clear});
                    const float yaw = r.facing == Facing::Road ? toRoad : r.facing == Facing::Houses ? toRoad + kPi : dice(0, 2 * kPi);
                    const int m = r.kind == CityKind::Lamp ? cat.of(CityKind::Lamp)[0] : cat.pick(r.kind, dice.bits());
                    if (m >= 0) put(out.small, m, p, yaw, Vec3(1, 1, 1) * dice(r.lo, r.hi), r.kind == CityKind::NewsBox || r.kind == CityKind::Moto ? cityBright(dice.bits()) : Vec3(1, 1, 1));
                    if ((r.kind == CityKind::Tree || r.kind == CityKind::Palm) && dice.chance(0.6f)) // al pie, el alcorque plantado
                        for (int q = 0; q < 4; ++q) small(shrub(), p + dir * dice(-0.9f, 0.9f) + in * dice(-0.35f, 0.45f), dice(0, 6.28f), dice(0.45f, 0.85f));
                    if (r.kind == CityKind::Planter) small(dice.chance(0.5f) ? CityKind::Bush : CityKind::Flowers, p + Vec3(0, 0.60f, 0), dice(0, 6), dice(0.42f, 0.55f));
                    if (r.kind == CityKind::Lamp && !cat.of(CityKind::Litter).empty()) // hojas al pie, en el bordillo
                        small(CityKind::Litter, a + dir * (at + dice(-4, 4)) - in * 0.22f + Vec3(0, 0.002f, 0), std::atan2(-dir.z, dir.x));
                    break;
                }
            }
        }
    }

    // Coches aparcados en cordón.
    void parking(const Vec3& a, const Vec3& b, const Vec3& in, float corner, float full = 1) {
        const Vec3 dir = normalize(b - a);
        const float len = length(b - a);
        for (float s = corner + 6; s < len - corner - 6; s += dice(5.7f, 6.6f)) {
            if (!dice.chance(plan.look().parked * full)) continue;
            const Vec3 p = a + dir * s - in * dice(1.15f, 1.35f);
            bool hydrant = false; // delante de una boca de incendios no se aparca
            for (const CityItem& it : out.small)
                if (cat.moulds[size_t(it.mould)].kind == CityKind::Hydrant && length(it.center - p) < 4.5f) hydrant = true;
            if (hydrant) continue;
            const bool covered = dice.chance(0.025f);
            const int m = cat.pick(covered ? CityKind::ParkedCar : CityKind::Car, dice.bits());
            if (m < 0) continue;
            const uint32_t color = dice.bits();
            // El sentido de la marcha, casi siempre.
            put(out.small, m, p, std::atan2(dir.x, dir.z) + (dice.chance(0.08f) ? kPi : 0) + dice(-0.02f, 0.02f), Vec3(1, 1, 1),
                covered ? Vec3(1, 1, 1) : cityCarColor(color));
        }
    }

    void block(int i, int j);
    void seafront(int j);
    void roads(int i, int j);
};

// Las marcas y los semáforos del cruce de la avenida i con la calle j, y las líneas de los tramos que salen de él hacia +z
// (la avenida) y hacia -x (la calle).
void Maker::roads(int i, int j) {
    const float ax = plan.avenueX(i), sz = plan.streetZ(j), ah = plan.avenueHalf(i), sh = plan.streetHalf(j);
    const float bx = plan.avenueX(i + 1), bh = plan.avenueHalf(i + 1), nz = plan.streetZ(j + 1), nh = plan.streetHalf(j + 1);
    ground(0, ax - ah, ax + ah, sz - sh, nz - nh, 0);         // avenida, con el cruce
    out.big.back().seed = roadSeed(i, j);
    ground(0, bx + bh, ax - ah, sz - sh, sz + sh, 0, 0);         // calle
    
    const int dash = cat.of(CityKind::Dash)[0], stripe = cat.of(CityKind::Crossing)[0], stop = cat.of(CityKind::StopLine)[0];
    const Vec3 one(1, 1, 1);
    const bool calm = plan.zone(i, j) == Zone::Quiet, lights = plan.signalized(i, j);
    // El eje, amarillo: doble y continuo cerca de los cruces o con dos carriles; si no, discontinuo. En los barrios, sólo junto al cruce.
    const int yellow = cat.of(CityKind::YellowLine)[0];
    const auto axis = [&](int lanes, const std::function<void(int, float, float)>& at, float length) {
        for (float s = 8.5f; s < length - 8.5f; s += 3) {
            const bool near = s < 24 || s > length - 24;
            if (lanes == 2 || near) { at(yellow, -0.13f, s); at(yellow, 0.13f, s); }
            else if (!calm && int(s / 3) % 3 == 0) at(yellow, 0, s);
        }
        for (float s = 9.7f; s < length - 9; s += 12) at(cat.of(CityKind::Stud)[0], 0.30f, s);
        if (lanes == 2) for (float s = 17.5f; s < length - 13; s += 18) for (float o : {-3.4f, 3.4f}) at(cat.of(CityKind::Stud)[1], o, s);
    };
    axis(plan.avenueLanes(i), [&](int m, float o, float s) { put(out.small, m, Vec3(ax + o, 0, sz + sh + s), 0, Vec3(1, 1, m == yellow ? 1.02f : 1), one); }, nz - nh - sz - sh);
    axis(plan.streetLanes(j), [&](int m, float o, float s) { put(out.small, m, Vec3(ax - ah - s, 0, sz + o), 0.5f * kPi, Vec3(1, 1, m == yellow ? 1.02f : 1), one); }, ax - ah - bx - bh);
    const auto lines = [&](float half, int lanes, const std::function<void(float, float, float)>& at, float length) {
        if (lanes == 2) for (float s = 13; s < length - 13; s += 9) { at(-3.4f, s, 1); at(3.4f, s, 1); }
        if (!calm) for (float s = 10; s < length - 10; s += 3) { at(-half + 2.35f, s, 0.7f); at(half - 2.35f, s, 0.7f); } // aparcamiento
    };
    lines(ah, plan.avenueLanes(i), [&](float o, float s, float w) { put(out.small, dash, Vec3(ax + o, 0, sz + sh + s), 0, Vec3(w, 1, 1.02f), one); }, nz - nh - sz - sh);
    lines(sh, plan.streetLanes(j), [&](float o, float s, float w) { put(out.small, dash, Vec3(ax - ah - s, 0, sz + o), 0.5f * kPi, Vec3(w, 1, 1.02f), one); }, ax - ah - bx - bh);
    // Pasos de peatones a los cuatro lados y su línea de detención.
    for (int side = -1; side <= 1; side += 2) {
        if (lights || !calm) for (float x = -ah + 1.0f; x < ah - 0.8f; x += 1.02f) put(out.small, stripe, Vec3(ax + x, 0, sz + float(side) * (sh + 4.2f)), 0, one, one);
        if (lights) put(out.small, stop, Vec3(ax + float(side) * 0.5f * ah, 0, sz + float(side) * (sh + 6.4f)), 0, Vec3(ah - 0.4f, 1, 1), one);
        for (float z = -sh + 1.0f; z < sh - 0.8f; z += 1.02f)
            if ((side < 0 || i > 0) && (lights || !calm)) put(out.small, stripe, Vec3(ax + float(side) * (ah + 4.2f), 0, sz + z), 0.5f * kPi, one, one);
        if (side < 0 || i > 0) put(out.small, stop, Vec3(ax + float(side) * (ah + 6.4f), 0, sz - float(side) * 0.5f * sh), 0.5f * kPi, Vec3(sh - 0.4f, 1, 1), one);
    }
    // Un semáforo por sentido, pasado el cruce, con su brazo sobre los carriles que lo miran.
    const int sig = cat.pick(CityKind::Signal, 0);
    if (!lights) {
        const int sign = cat.of(CityKind::StopSign)[0];
        put(out.small, sign, Vec3(ax - ah - 3.6f, kKerb, sz + sh + 0.9f), -0.5f * kPi, one, one); // los que llegan hacia +x
        put(out.small, sign, Vec3(ax + ah + 3.6f, kKerb, sz - sh - 0.9f), 0.5f * kPi, one, one);
    } else if (sig >= 0) {
        // (su cara de luces es +z y su brazo va hacia -x)
        put(out.small, sig, Vec3(ax + ah + 1.6f, kKerb, sz - sh - 1.6f), 0, one, one);   // para los que van hacia -z
        put(out.small, sig, Vec3(ax - ah - 1.6f, kKerb, sz + sh + 1.6f), kPi, one, one); // hacia +z
        if (i > 0) put(out.small, sig, Vec3(ax + ah + 1.6f, kKerb, sz + sh + 1.6f), -0.5f * kPi, one, one); // hacia +x
        put(out.small, sig, Vec3(ax - ah - 1.6f, kKerb, sz - sh - 1.6f), 0.5f * kPi, one, one);             // hacia -x
    }
    // Flechas en los carriles, antes de la línea de detención.
    const auto& arrows = cat.of(CityKind::Arrow);
    if (arrows.size() > 1 && lights) {
        const int lanes = plan.avenueLanes(i), across = plan.streetLanes(j);
        for (int l = 0; l < lanes; ++l)
            for (int d = -1; d <= 1; d += 2) // (la punta mira a -z)
                put(out.small, arrows[l == lanes - 1 && lanes > 1 ? 1 : 0], Vec3(ax - float(d) * (lanes == 1 ? 1.65f : 1.75f + 3.3f * float(l)), 0, sz - float(d) * (sh + 11.0f)), d > 0 ? kPi : 0, one, one);
        for (int l = 0; l < across; ++l)
            put(out.small, arrows[l == across - 1 && across > 1 ? 1 : 0], Vec3(ax - ah - 11.0f, 0, sz + (across == 1 ? 1.65f : 1.75f + 3.3f * float(l))), -0.5f * kPi, one, one);
    }
    small(CityKind::StreetSign, Vec3(ax - ah - 1.0f, kKerb, sz + sh + 2.6f), 0);
    for (int k = 0; k < 6; ++k)
        if (dice.chance(0.7f)) small(CityKind::Manhole, Vec3(ax + dice(-0.6f, 0.6f) * ah, -0.028f, sz + dice(-0.5f * sh, nz - sz - nh)), dice(0, 6));
    for (int k = 0; k < 4; ++k)
        if (dice.chance(0.7f)) small(CityKind::Manhole, Vec3(ax - ah - dice(2.0f, ax - ah - bx - bh), -0.028f, sz + dice(-0.6f, 0.6f) * sh), dice(0, 6));
}

void Maker::block(int i, int j) {
    const float x1 = plan.avenueX(i) - plan.avenueHalf(i), x0 = plan.avenueX(i + 1) + plan.avenueHalf(i + 1);
    const float z0 = plan.streetZ(j) + plan.streetHalf(j), z1 = plan.streetZ(j + 1) - plan.streetHalf(j + 1);
    const Zone zone = plan.zone(i, j);
    const float density = plan.density(i, j);
    roads(i, j);
    // La acera cubre la manzana entera, menos las esquinas, que van en curva.
    const float R = kCityCorner;
    ground(1, x0 + R, x1 - R, z0 + 0.18f, z1 - 0.18f, kKerb);
    ground(1, x0 + 0.18f, x0 + R, z0 + R, z1 - R, kKerb);
    ground(1, x1 - R, x1 - 0.18f, z0 + R, z1 - R, kKerb);
    const auto kerb = [&](float x, float z, float yaw, float len) { put(out.big, cat.of(CityKind::Kerb)[0], Vec3(x, 0, z), yaw, Vec3(1, 1, len), Vec3(1, 1, 1)); };
    kerb(x1, 0.5f * (z0 + z1), 0, z1 - z0 - 2 * R);
    kerb(x0, 0.5f * (z0 + z1), kPi, z1 - z0 - 2 * R);
    kerb(0.5f * (x0 + x1), z1, -0.5f * kPi, x1 - x0 - 2 * R);
    kerb(0.5f * (x0 + x1), z0, 0.5f * kPi, x1 - x0 - 2 * R);
    const auto under = [&](float a0, float b0, int avenue, int street) { // el asfalto que queda fuera de la curva
        ground(0, a0, a0 + R, b0, b0 + R, 0);
        out.big.back().seed = roadSeed(avenue, street);
    };
    under(x1 - R, z0, i, j);
    under(x1 - R, z1 - R, i, j + 1);
    under(x0, z0, i + 1, j);
    under(x0, z1 - R, i + 1, j + 1);
    const int corner_ = cat.of(CityKind::Corner)[0], tactile = cat.of(CityKind::Tactile)[0];
    put(out.big, corner_, Vec3(x1 - R, 0, z1 - R), 0, Vec3(1, 1, 1), Vec3(1, 1, 1));
    put(out.big, corner_, Vec3(x1 - R, 0, z0 + R), 0.5f * kPi, Vec3(1, 1, 1), Vec3(1, 1, 1));
    put(out.big, corner_, Vec3(x0 + R, 0, z0 + R), kPi, Vec3(1, 1, 1), Vec3(1, 1, 1));
    put(out.big, corner_, Vec3(x0 + R, 0, z1 - R), -0.5f * kPi, Vec3(1, 1, 1), Vec3(1, 1, 1));
    for (float z : {z0 + R + 0.9f, z1 - R - 0.9f}) for (float x : {x0 + 0.62f, x1 - 0.62f}) put(out.small, tactile, Vec3(x, kKerb, z), 0.5f * kPi, Vec3(1, 1, 1), Vec3(1, 1, 1));
    const float walkA = 4.6f, walkS = 3.4f, bx0 = x0 + walkA, bx1 = x1 - walkA, bz0 = z0 + walkS, bz1 = z1 - walkS;
    {
        // Las esquinas quedan despejadas para los pasos de peatones.
        for (float x : {x0, x1}) for (float z : {z0, z1}) taken.push_back({x, z, 5.2f});
        const float corner = 5.5f;
        if (zone != Zone::Quiet) {
            kerbSide(Vec3(x1, 0, z0), Vec3(x1, 0, z1), Vec3(-1, 0, 0), zone, corner);
            kerbSide(Vec3(x0, 0, z1), Vec3(x0, 0, z0), Vec3(1, 0, 0), zone, corner);
            kerbSide(Vec3(x0, 0, z0), Vec3(x1, 0, z0), Vec3(0, 0, 1), zone, corner);
            kerbSide(Vec3(x1, 0, z1), Vec3(x0, 0, z1), Vec3(0, 0, -1), zone, corner);
        }
        const float full = zone == Zone::Quiet ? 0.30f : 1.0f;
        parking(Vec3(x1, 0, z0), Vec3(x1, 0, z1), Vec3(-1, 0, 0), corner, full); // se circula por la derecha
        parking(Vec3(x0, 0, z1), Vec3(x0, 0, z0), Vec3(1, 0, 0), corner, full);
        parking(Vec3(x0, 0, z0), Vec3(x1, 0, z0), Vec3(0, 0, 1), corner, full);
        parking(Vec3(x1, 0, z1), Vec3(x0, 0, z1), Vec3(0, 0, -1), corner, full);
    }
    // En los barrios bajos la luz va por postes de madera, a un lado del callejón de atrás.
    if (zone == Zone::Mixed || zone == Zone::Quiet) {
        const int wire = cat.of(CityKind::Wire)[0];
        const float px = zone == Zone::Quiet ? x1 - 1.0f : 0.5f * (bx0 + bx1) + 1.9f, step = (z1 - z0 + plan.streetHalf(j) + plan.streetHalf(j + 1)) / 3;
        for (int k = 0; k < 3; ++k) { // el vano que cruza la calle engancha con la manzana siguiente si también los tiene
            const float z = z0 + 2.0f + step * float(k);
            put(out.small, cat.pick(CityKind::PowerPole, dice.bits()), Vec3(px, kKerb, z), 0, Vec3(1, 1, 1), Vec3(1, 1, 1));
            if (k < 2) put(out.small, wire, Vec3(px, kKerb, z), 0, Vec3(1, 1, step), Vec3(1, 1, 1));
        }
        if (plan.zone(i, j + 1) == zone) {
            const float nx = px, za = z0 + 2.0f + step * 2, zb = plan.streetZ(j + 1) + plan.streetHalf(j + 1) + 2.0f;
            put(out.small, wire, Vec3(nx, kKerb, za), 0, Vec3(1, 1, zb - za), Vec3(1, 1, 1));
        }
    }
    for (float x : {x0 - 0.36f, x1 + 0.36f})
        for (float z : {z0 + 7.0f, z1 - 7.0f}) small(CityKind::Drain, Vec3(x, 0.002f, z), 0.5f * kPi);
    for (int k = 0; k < 26; ++k) { // hojas y papeles junto al bordillo y las paredes
        const bool longSide = dice.chance(0.6f), wall = dice.chance(0.4f);
        const float off = wall ? 4.2f : -0.25f;
        const Vec3 p = longSide ? Vec3(dice.chance(0.5f) ? x0 + off : x1 - off, wall ? kKerb + 0.004f : 0.002f, dice(z0 + 4, z1 - 4)) : Vec3(dice(x0 + 4, x1 - 4), wall ? kKerb + 0.004f : 0.002f, dice.chance(0.5f) ? z0 + (wall ? 3.0f : off) : z1 - (wall ? 3.0f : off));
        small(CityKind::Litter, p, longSide ? 0.5f * kPi : 0, dice(0.7f, 1.3f));
    }
    if (zone == Zone::Quiet) {
        suburb(x0, x1, z0, z1);
        return;
    }
    if (zone == Zone::Park) {
        ground(3, bx0, bx1, bz0, bz1, kKerb + 0.02f);
        const float cx = 0.5f * (bx0 + bx1), cz = 0.5f * (bz0 + bz1);
        ground(4, cx - 1.6f, cx + 1.6f, bz0 - 0.1f, bz1 + 0.1f, kKerb + 0.035f);
        ground(4, bx0 - 0.1f, bx1 + 0.1f, cz - 1.6f, cz + 1.6f, kKerb + 0.036f);
        ground(4, cx - 6, cx + 6, cz - 6, cz + 6, kKerb + 0.037f);
        
        for (int k = 0; k < 150; ++k) {
            const float x = dice(bx0 + 2, bx1 - 2), z = dice(bz0 + 2, bz1 - 2);
            if (std::fabs(x - cx) < 3.2f || std::fabs(z - cz) < 3.2f || (std::fabs(x - cx) < 8 && std::fabs(z - cz) < 8)) continue;
            const bool tree = dice.chance(0.40f);
            if (!isFree(x, z, tree ? 2.4f : 0.9f)) continue;
            taken.push_back({x, z, tree ? 2.4f : 0.9f});
            small(tree ? leafy() : shrub(), Vec3(x, kKerb, z), dice(0, 6.28f), tree ? dice(0.9f, 1.35f) : dice(0.9f, 1.5f));
        }
        for (int k = 0; k < 4; ++k) {
            const float a = 0.5f * kPi * float(k) + 0.25f * kPi;
            small(CityKind::Bench, Vec3(cx + 6.6f * std::sin(a), kKerb, cz + 6.6f * std::cos(a)), a + kPi);
        }
        const int lamp = cat.of(CityKind::Lamp).back();
        for (float s = bz0 + 4; s < bz1; s += 17) put(out.small, lamp, Vec3(cx + 2.1f, kKerb, s), 0, Vec3(1, 1, 1), Vec3(1, 1, 1));
        for (float s = bx0 + 4; s < bx1; s += 17) put(out.small, lamp, Vec3(s, kKerb, cz + 2.1f), 0, Vec3(1, 1, 1), Vec3(1, 1, 1));
        return;
    }
    // Dos hileras de edificios, cada una a su avenida, y en medio el callejón.
    const float alley = zone == Zone::Quiet ? 3.0f : 5.5f, depth = 0.5f * (bx1 - bx0 - alley);
    row(bx1, 1, bz0, bz1, depth, zone, density);
    row(bx0, -1, bz0, bz1, depth, i == 0 ? Zone::Mixed : zone, density);
    const float mx = 0.5f * (bx0 + bx1);
    if (zone == Zone::Quiet) ground(3, mx - 0.5f * alley - 9, mx + 0.5f * alley + 9, bz0, bz1, kKerb + 0.02f);
    else ground(0, mx - 0.5f * alley, mx + 0.5f * alley, bz0 - walkS + 0.2f, bz1 + walkS - 0.2f, kKerb + 0.01f);
    if (zone == Zone::Quiet) return;
    for (const Rule& r : kRules) {
        if (r.anchor != Anchor::Alley || !(r.zones & bit(zone))) continue;
        for (int side = -1; side <= 1; side += 2)
            for (float s = bz0 + 3 + dice(0, r.every); s < bz1 - 3; s += r.every) {
                if (!dice.chance(r.chance * std::min(1.0f, plan.look().furniture))) continue;
                const int group = r.kind == CityKind::OldBin || r.kind == CityKind::Dumpster ? 1 : 1 + dice.pick(4); // la basura se amontona
                for (int k = 0; k < group; ++k) {
                    const float x = mx + float(side) * (0.5f * alley - r.offset - 0.3f * dice()), z = s + dice(-r.jitter, r.jitter) * 0.35f;
                    if (!isFree(x, z, r.clear * 0.8f)) continue;
                    taken.push_back({x, z, r.clear * 0.8f});
                    small(r.kind, Vec3(x, kKerb + 0.01f, z), r.kind == CityKind::Dumpster ? (side > 0 ? -0.5f : 0.5f) * kPi + dice(-0.08f, 0.08f) : dice(0, 6.28f), dice(r.lo, r.hi));
                }
            }
    }
}

void Maker::vacant(float front, float side, float z0, float z1, float depth) {
    // Un solar: aparcamiento de grava y asfalto viejo, con su alambrada, un contenedor y a veces un anuncio.
    const float back = front - side * (depth - 0.4f), a = std::min(front, back), b = std::max(front, back);
    const bool paved = dice.chance(0.65f);
    ground(paved ? 0 : 3, a, b, z0, z1, kKerb + 0.012f);
    const auto at = [&](float in, float z) { return Vec3(front - side * in, kKerb + 0.012f, z); };
    if (paved)
        for (float z = z0 + 1.7f; z < z1 - 1.3f; z += 2.7f)
            for (int r = 0; r < 2; ++r)
                if (dice.chance(0.55f)) put(out.small, cat.pick(CityKind::Car, dice.bits()), at(r ? depth - 3.6f : 4.6f, z), (dice.chance(0.5f) ? 0.5f : -0.5f) * kPi + dice(-0.04f, 0.04f), Vec3(1, 1, 1), cityCarColor(dice.bits()));
    fence(CityKind::ChainPanel, at(0.3f, z0 + 0.1f), at(depth - 0.5f, z0 + 0.1f));
    fence(CityKind::ChainPanel, at(0.3f, z1 - 0.1f), at(depth - 0.5f, z1 - 0.1f));
    fence(CityKind::ChainPanel, at(0.3f, z0 + 5.5f), at(0.3f, z1));
    small(CityKind::Dumpster, at(depth - 1.4f, z0 + 1.6f), side * 0.5f * kPi);
    if (dice.chance(0.4f)) small(CityKind::Billboard, at(depth - 4.0f, 0.5f * (z0 + z1)), side * 0.5f * kPi + dice(-0.3f, 0.3f));
    for (int k = 0; k < 46; ++k) {
        const bool edge = dice.chance(0.75f);
        const float z = edge ? (dice.chance(0.5f) ? z0 + dice(0.1f, 0.7f) : z1 - dice(0.1f, 0.7f)) : dice(z0, z1);
        small(dice.chance(0.8f) || paved ? CityKind::Weed : CityKind::Bush, at(dice(0.5f, depth - 0.6f), z), dice(0, 6.28f), dice(1.2f, 3.2f));
    }
    if (!paved) for (int k = 0; k < 3; ++k) small(leafy(), at(dice(4, depth - 2), dice(z0 + 2, z1 - 2)), dice(0, 6.28f), dice(0.7f, 1.1f));
}

// Casas en su parcela: césped hasta el bordillo, acera estrecha, entrada de coche, valla, árboles delante y sobre todo detrás.
void Maker::suburb(float x0, float x1, float z0, float z1) {
    const float R = kCityCorner + 0.6f, y = kKerb + 0.014f, verge = 2.1f, walk = 3.6f;
    // La acera cubre toda la manzana: encima, el césped de la mediana y el de las parcelas.
    ground(3, x1 - verge, x1 - 0.2f, z0 + R + 2.2f, z1 - R - 2.2f, y);
    ground(3, x0 + 0.2f, x0 + verge, z0 + R + 2.2f, z1 - R - 2.2f, y);
    ground(3, x0 + R + 2.2f, x1 - R - 2.2f, z0 + 0.2f, z0 + verge, y);
    ground(3, x0 + R + 2.2f, x1 - R - 2.2f, z1 - verge, z1 - 0.2f, y);
    ground(3, x0 + walk, x1 - walk, z0 + walk, z1 - walk, y);
    const float mid = 0.5f * (x0 + x1);
    const float amount = plan.look().vegetation;
    const Vec3 one(1, 1, 1);
    std::vector<int> recent;
    for (int s = -1; s <= 1; s += 2) {
        const float side = float(s), kerbX = s > 0 ? x1 : x0, front = kerbX - side * walk, depth = std::fabs(front - mid) - 0.3f;
        const auto at = [&](float in, float z) { return Vec3(front - side * in, y, z); }; // in: hacia el fondo de la parcela
        float z = z0 + walk + 0.4f;
        CityKind before = CityKind::FencePanel;
        while (z < z1 - walk - 11) {
            float w = dice(13.5f, 19.5f);
            if (z + w > z1 - walk - 11) w = z1 - walk - 0.4f - z;
            const float zEnd = z + w;
            // La casa que quepa, y al lado contrario la entrada del coche.
            int house = -1;
            for (int k = 0; k < 16 && house < 0; ++k) {
                const int m = cat.pick(CityKind::House, dice.bits());
                const CityMould& q = cat.moulds[size_t(m)];
                if (std::find(recent.begin(), recent.end(), m) != recent.end() && k < 13) continue; // ni la de al lado ni la de más allá
                if (q.hi.x - q.lo.x < w - 4.6f && q.hi.z - q.lo.z < depth - 6) house = m;
            }
            recent.push_back(house);
            if (recent.size() > 5) recent.erase(recent.begin());
            const bool right = dice.chance(0.5f);
            const float drive = right ? zEnd - 1.9f : z + 1.9f;
            const float setback = dice(5.2f, 8.4f);
            float hw = 4, hd = 8, hz = 0.5f * (z + zEnd);
            if (house >= 0) {
                const CityMould& q = cat.moulds[size_t(house)];
                hw = 0.5f * (q.hi.x - q.lo.x);
                hd = q.hi.z - q.lo.z;
                hz = right ? z + 0.8f + hw + dice(0, std::max(0.0f, w - 2 * hw - 4.8f)) : zEnd - 0.8f - hw - dice(0, std::max(0.0f, w - 2 * hw - 4.8f));
                const Vec3 tint = kPastel[dice.pick(int(std::size(kPastel)))];
                put(out.big, house, at(std::min(setback, depth - hd - 0.5f), hz) - Vec3(0, 0.03f, 0), side * 0.5f * kPi + dice(-0.02f, 0.02f), one, tint);
                for (float k = -hd; k <= 0; k += 1.6f) taken.push_back({front - side * (setback - k * 1.0f), hz, hw + 0.3f});
            }
            // Entrada de hormigón del bordillo al costado de la casa, y del porche a la acera.
            const float deep = setback + dice(3.0f, 7.0f);
            const float ga = front - side * deep, gb = kerbX - side * 0.2f;
            ground(1, std::min(ga, gb), std::max(ga, gb), drive - 1.45f, drive + 1.45f, y + 0.008f);
            for (float k = 0; k < deep; k += 1.5f) taken.push_back({front - side * k, drive, 1.5f});
            const float pa = front - side * setback, pb = front;
            ground(1, std::min(pa, pb), std::max(pa, pb), hz - 0.55f, hz + 0.55f, y + 0.007f);
            if (dice.chance(0.78f)) put(out.small, cat.pick(CityKind::Car, dice.bits()), at(deep - 2.7f, drive + dice(-0.15f, 0.15f)), (dice.chance(0.7f) ? -side : side) * 0.5f * kPi + dice(-0.03f, 0.03f), one, cityCarColor(dice.bits()));
            else if (dice.chance(0.25f)) small(CityKind::Boat, at(deep - 3.0f, drive), side * 0.5f * kPi, 0.85f);
            if (dice.chance(0.35f) && deep > 9.5f) put(out.small, cat.pick(CityKind::Car, dice.bits()), at(deep - 8.0f, drive), -side * 0.5f * kPi, one, cityCarColor(dice.bits()));
            small(CityKind::MailPost, Vec3(kerbX - side * 0.55f, y, drive + (right ? -2.0f : 2.0f)), side * 0.5f * kPi, 1, cityBright(dice.bits()));
            for (int k = 0; k < 2; ++k) small(CityKind::Wheelie, at(setback + 1.0f + 0.75f * float(k), hz + (right ? hw + 0.5f : -hw - 0.5f)), dice(-0.2f, 0.2f) + (right ? 0.0f : kPi));
            // Arriates pegados a la fachada y a los costados.
            for (float q = hz - hw; q <= hz + hw; q += dice(0.55f, 1.15f)) if (std::fabs(q - hz) > 0.9f && dice.chance(0.80f * std::min(1.2f, amount))) small(shrub(), at(setback - dice(0.5f, 1.1f), q), dice(0, 6.28f), dice(0.6f, 1.15f));
            for (float q = 0.5f; q < hd; q += dice(0.9f, 1.8f)) if (dice.chance(0.6f * std::min(1.2f, amount))) small(shrub(), at(setback + q, hz + (right ? -hw - 0.5f : hw + 0.5f)), dice(0, 6.28f), dice(0.7f, 1.3f));
            // Lindes: valla de madera, alambrada con enredo, seto o nada; el fondo, casi siempre cerrado.
            const CityKind line = dice.chance(0.42f) ? CityKind::FencePanel : dice.chance(0.5f) ? CityKind::ChainPanel : CityKind::Hedge;
            const float from = line == CityKind::FencePanel ? setback + 1.5f : 0.8f;
            if (line != CityKind::Hedge) fence(line, at(from, zEnd), at(depth, zEnd));
            for (float q = from; q < depth; q += dice(1.0f, 2.2f)) if (dice.chance(line == CityKind::Hedge ? 0.92f : 0.45f)) small(line == CityKind::Hedge ? CityKind::Bush : shrub(), at(q, zEnd - dice(0.2f, 0.8f)), dice(0, 6.28f), dice(0.8f, 1.35f));
            if (s > 0) fence(dice.chance(0.7f) ? CityKind::FencePanel : before, at(depth, z), at(depth, zEnd));
            before = line == CityKind::Hedge ? before : line;
            // Árboles: alguno delante; el fondo, tupido, que es lo que asoma por encima de los tejados.
            const auto tree = [&](float in, float tz, float clear, float lo, float hi) {
                const Vec3 p = at(in, tz);
                if (!isFree(p.x, p.z, clear)) return;
                taken.push_back({p.x, p.z, clear});
                small(leafy(), p, dice(0, 6.28f), dice(lo, hi));
                for (int k = 0; k < 5; ++k) if (dice.chance(0.55f)) small(shrub(), p + Vec3(dice(-1.2f, 1.2f), 0, dice(-1.2f, 1.2f)), dice(0, 6.28f), dice(0.6f, 1.2f));
            };
            const int ahead = int(amount * dice(1.0f, 3.4f)), behind = int(amount * dice(4.0f, 8.0f));
            for (int k = 0; k < ahead; ++k) tree(dice(1.4f, setback - 1.8f), dice(z + 1, zEnd - 1), 1.4f, 0.65f, 1.0f);
            for (int k = 0; k < behind; ++k) tree(dice(setback + hd + 0.5f, depth - 0.6f), dice(z + 0.8f, zEnd - 0.8f), 1.5f, 0.8f, 1.35f);
            if (dice.chance(0.5f)) small(CityKind::Picnic, at(std::min(depth - 2, setback + hd + 2.5f), hz), dice(0, 6.28f));
            for (int k = 0; k < int(34 * amount); ++k) small(CityKind::Weed, at(dice(-1.0f, depth), dice(z, zEnd)), dice(0, 6.28f), dice(0.9f, 2.4f));
            // La mediana: hierbas y algún árbol joven.
            if (dice.chance(0.45f * amount)) {
                const Vec3 p(kerbX - side * 1.15f, y, dice(z + 3, zEnd - 3));
                if (std::fabs(p.z - drive) > 2.4f) small(leafy(), p, dice(0, 6.28f), dice(0.55f, 0.85f));
            }
            for (int k = 0; k < 9; ++k) small(CityKind::Weed, Vec3(kerbX - side * dice(0.25f, 2.1f), y, dice(z, zEnd)), dice(0, 6.28f), dice(1.0f, 2.2f));
            z = zEnd;
        }
        // Farolas, pocas: van en los postes o sueltas.
        put(out.big, cat.of(CityKind::Lamp)[1 % cat.of(CityKind::Lamp).size()], Vec3(kerbX - side * 0.7f, kKerb, 0.5f * (z0 + z1) + 7.0f * side), side * 0.5f * kPi, one, one);
    }
}

// El paseo marítimo: acera, césped con palmeras, el paseo de adoquín, la arena y el mar.
void Maker::seafront(int j) {
    const float x0 = plan.avenueX(0) + plan.avenueHalf(0), z0 = plan.streetZ(j) + (-plan.streetHalf(j)), z1 = plan.streetZ(j + 1) - plan.streetHalf(j + 1);
    const float walk = x0 + 3.6f, green = walk + 11, path = green + 5.5f, beach = path + 58, water = beach + 34;
    put(out.big, cat.of(CityKind::Kerb)[0], Vec3(x0, 0, 0.5f * (z0 + z1)), kPi, Vec3(1, 1, z1 - z0), Vec3(1, 1, 1));
    ground(1, x0 + 0.18f, walk, z0, z1, kKerb);
    ground(3, walk, green, z0, z1, kKerb + 0.03f);
    ground(4, green, path, z0, z1, kKerb + 0.02f);
    ground(5, path, path + 0.45f, z0, z1, kKerb + 0.45f);
    ground(2, path + 0.45f, beach, z0, z1, kKerb + 0.05f);
    { // la orilla, en pendiente
        CityItem& it = put(out.big, cat.of(CityKind::Unit)[2], Vec3(0.5f * (beach + water), 0, 0.5f * (z0 + z1)), 0, Vec3(water - beach, 1, z1 - z0), Vec3(1, 1, 1));
        const float drop = 2.2f;
        it.m[1][0] = -drop;
        it.m[1][3] = kKerb + 0.05f - 0.5f * drop;
    }
    // El mar, hasta el horizonte.
    CityItem& sea = put(out.big, cat.of(CityKind::Unit)[6], Vec3(beach + 4000, -0.95f, 0.5f * (z0 + z1)), 0, Vec3(8000 - 8, 1, z1 - z0), Vec3(beach, 0, 0));
    sea.tint = Vec3(beach, water, 1);
    sea.center = Vec3(beach + 60, -1, 0.5f * (z0 + z1));
    sea.radius = 4000;
    
    const float len = z1 - z0;
    const Vec3 one(1, 1, 1);
    const CityLook& look = plan.look();
    parking(Vec3(x0, 0, z1), Vec3(x0, 0, z0 + 2 * plan.streetHalf(j)), Vec3(1, 0, 0), 4);
    for (float s = 5; s < len; s += 31) {
        const Vec3 p(x0 + 0.65f, kKerb, z0 + s);
        taken.push_back({p.x, p.z, 0.8f});
        put(out.small, cat.of(CityKind::Lamp)[0], p, -0.5f * kPi, one, one);
    }
    const int classic = cat.of(CityKind::Lamp).back();
    for (float s = 9; s < len; s += 21) put(out.small, classic, Vec3(green - 0.5f, kKerb, z0 + s), 0.5f * kPi, one, one);
    // Palmeras: en grupos de dos o tres que se abren, no en fila.
    for (float s = 3; s < len - 2; s += 7.5f / std::max(0.3f, look.vegetation)) {
        const int n = 1 + dice.pick(3);
        const float gx = dice(walk + 1.6f, green - 1.8f), gz = z0 + s + dice(-1.5f, 1.5f);
        for (int k = 0; k < n; ++k) {
            const float x = gx + (k ? dice(-1.3f, 1.3f) : 0), z = gz + (k ? dice(-1.3f, 1.3f) : 0);
            if (!isFree(x, z, 0.7f)) continue;
            taken.push_back({x, z, 0.7f});
            small(dice.chance(0.82f) ? CityKind::Palm : leafy(), Vec3(x, kKerb, z), dice(0, 6.28f), dice(0.75f, 1.15f));
        }
        for (int k = 0; k < 4; ++k)
            if (dice.chance(0.5f * std::min(look.vegetation, 1.6f))) small(shrub(), Vec3(gx + dice(-2.2f, 2.2f), kKerb, gz + dice(-2.4f, 2.4f)), dice(0, 6.28f), dice(0.7f, 1.4f));
    }
    for (float s = 7; s < len - 4; s += 14)
        if (dice.chance(0.75f * std::min(1.2f, look.furniture))) small(CityKind::Bench, Vec3(path - 0.75f, kKerb + 0.02f, z0 + s + dice(-2, 2)), 0.5f * kPi);
    for (float s = 12; s < len - 4; s += 37) small(CityKind::OldBin, Vec3(path - 0.6f, kKerb + 0.02f, z0 + s + dice(-3, 3)), dice(0, 6));
    // La playa: sombrillas con sus tumbonas mirando al mar, más juntas cerca de la caseta del socorrista.
    const float hut = z0 + len * dice(0.35f, 0.65f);
    if (dice.chance(0.7f)) {
        small(CityKind::Lifeguard, Vec3(beach - 17, kKerb + 0.02f, hut), 0.5f * kPi, 1, kPastel[dice.pick(int(std::size(kPastel)))]);
        taken.push_back({beach - 17, hut, 7});
        small(CityKind::Buoy, Vec3(beach - 14.4f, 2.3f, hut + 1.9f), 0.5f * kPi);
    }
    const Vec3 fabric = kAwning[dice.pick(int(std::size(kAwning)))];
    for (float x = path + 14; x < beach - 6; x += 6.5f)
        for (float s = 4; s < len - 3; s += 6.0f) {
            const float crowd = std::exp(-0.0009f * (z0 + s - hut) * (z0 + s - hut));
            if (!dice.chance((0.22f + 0.5f * crowd) * std::min(1.4f, look.furniture))) continue;
            const float px = x + dice(-1.6f, 1.6f), pz = z0 + s + dice(-1.4f, 1.4f), turn = 0.5f * kPi + dice(-0.25f, 0.25f);
            if (!isFree(px, pz, 2.0f)) continue;
            taken.push_back({px, pz, 2.0f});
            const Vec3 color = dice.chance(0.7f) ? fabric : kAwning[dice.pick(int(std::size(kAwning)))];
            small(CityKind::Umbrella, Vec3(px, kKerb + 0.05f, pz), dice(0, 6), dice(0.95f, 1.1f), color);
            for (int k = -1; k <= 1; k += 2)
                if (dice.chance(0.85f)) small(CityKind::Lounger, Vec3(px + 0.25f, kKerb + 0.05f, pz + 0.72f * float(k)), turn, 1, color);
        }
}

} // namespace

CityBlock CityPlan::build(int i, int j, bool detailed, const CityCatalog& cat) const {
    CityBlock b;
    b.i = i;
    b.j = j;
    b.detailed = detailed;
    Maker m{*this, cat, b, Dice{mix(uint32_t(cfg.seed), uint32_t(i * 4096 + j + 70000), 5)}, {}};
    if (i < 0) m.seafront(j);
    else m.block(i, j);
    if (!detailed) b.small = {};
    b.big.shrink_to_fit();
    b.green.shrink_to_fit();
    b.small.shrink_to_fit();
    b.lo = Vec3(1e9f, -3, 1e9f);
    b.hi = Vec3(-1e9f, 0, -1e9f);
    for (const auto* list : {&b.big, &b.green, &b.small})
        for (const CityItem& it : *list) {
            if (it.radius > 1000) continue; // el mar no cuenta
            b.lo = Vec3(std::min(b.lo.x, it.center.x - it.radius), -3, std::min(b.lo.z, it.center.z - it.radius));
            b.hi = Vec3(std::max(b.hi.x, it.center.x + it.radius), std::max(b.hi.y, it.center.y + it.radius), std::max(b.hi.z, it.center.z + it.radius));
        }
    return b;
}
