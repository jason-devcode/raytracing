#include "city_moulds.h"
#include "instance_builder.h" // hash01
#include "mesh_builder.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>

namespace {

constexpr float kPi = 3.14159265f;
const Vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);

// Clases de superficie que termina de dibujar el shader (Mesh::Material::kind; rt/city.glsl).
enum { kPlainKind = 0, kTinted = 1, kRoomWindow = 2, kGround = 3, kSea = 4, kNeon = 5, kCurtainWall = 6, kLight = 7, kPaint = 8, kBark = 9, kBlades = 10, kMural = 11 };

// Los materiales comunes, por orden.
enum Mat {
    mPlaster, mPlasterWhite, mConcrete, mBrick, mTrim, mFrame, mFrameWhite, mWindow, mCurtain, mShop, mMetal, mDark, mRoof,
    mAwning, mGlass, mBark, mFrond, mFrondDry, mLeaf, mHedge, mPetal, mPole, mPaintWhite, mPaintYellow,
    mNeonPink, mNeonCyan, mNeonAmber, mNeonGreen, mNeonViolet, mNeonWhite, mLamp, mSignal, mCarPaint, mCarGlass, mTyre, mRim, mPlastic, mCarDark, mPlate,
    mOptic, mRearOptic, mBlades,
    mTileRoof, mMural, mGraffiti, mPoster, mLeafLitter, mPaper, mSign, mSignLight, mNewsBox, mMailBox, mCone,
    mWood, mCanvas, mCanvasWhite, mTile, mBeacon,
    mGroundKerb, mTactile, mGroundRoad, mGroundWalk, mGroundSand, mGroundGrass, mGroundBrick, mGroundRoof, mGroundSea,
    mCount
};

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::vector<Mesh::Material> commonMaterials(const std::string& folder) {
    std::vector<Mesh::Material> m(size_t(mCount) + kCityReliefs);
    const auto set = [&](Mat i, const char* name, Vec3 kd, float rough, float metal = 0, int kind = 0, float param = 0) -> Mesh::Material& {
        Mesh::Material& x = m[size_t(i)];
        x.name = name;
        x.kd = kd;
        x.roughness = rough;
        x.metallic = metal;
        x.kind = kind;
        x.param = param;
        x.pbr = true;
        x.reflectivity = 0;
        return x;
    };
    const auto surface = [&](Mesh::Material& x, const std::string& name) {
        x.textureData = readFile(folder + "/" + name + "/Diffuse.jpg");
        x.normalTextureData = readFile(folder + "/" + name + "/nor_gl.jpg");
        x.roughTextureData = readFile(folder + "/" + name + "/arm.jpg");
        x.roughness = 1.0f;
        x.metallic = 0.0f;
    };
    surface(set(mPlaster, "enfoscado", {1.55f, 1.55f, 1.55f}, 1, 0, kTinted), "grey_plaster_02");
    surface(set(mPlasterWhite, "enfoscado blanco", {0.68f, 0.66f, 0.61f}, 1, 0, kTinted, 2), "grey_plaster_02");
    surface(set(mConcrete, "hormigon", {0.44f, 0.43f, 0.41f}, 1, 0, kTinted, 2), "grey_plaster_02");
    set(mBrick, "ladrillo", {0.36f, 0.16f, 0.11f}, 0.85f, 0, kTinted, 3); // (lo dibuja el shader, pieza a pieza)
    surface(set(mTrim, "moldura", {0.66f, 0.64f, 0.59f}, 0.6f, 0, kTinted, 2), "grey_plaster_02");
    set(mFrame, "carpinteria oscura", {0.045f, 0.047f, 0.05f}, 0.38f, 0.6f);
    set(mFrameWhite, "carpinteria blanca", {0.74f, 0.74f, 0.72f}, 0.42f);
    set(mWindow, "ventana", {0.02f, 0.022f, 0.025f}, 0.03f, 0, kRoomWindow, 0);
    set(mCurtain, "muro cortina", {0.02f, 0.03f, 0.04f}, 0.03f, 0, kCurtainWall, 0);
    set(mShop, "escaparate", {0.02f, 0.022f, 0.025f}, 0.03f, 0, kRoomWindow, 1);
    set(mMetal, "metal", {0.55f, 0.56f, 0.58f}, 0.34f, 1);
    set(mDark, "metal oscuro", {0.035f, 0.036f, 0.04f}, 0.45f, 0.5f);
    set(mRoof, "cubierta", {0.24f, 0.24f, 0.235f}, 0.9f);
    set(mAwning, "toldo", {1, 1, 1}, 0.85f, 0, kTinted, 1); // (su color lo pone el shader)
    set(mGlass, "vidrio", {0.86f, 0.93f, 0.92f}, 0).transmission = 1;
    set(mBark, "corteza de palmera", {0.27f, 0.235f, 0.195f}, 0.95f, 0, kBark);
    set(mFrond, "hoja de palmera", {0.10f, 0.185f, 0.045f}, 0.42f).leaf = true;
    set(mFrondDry, "hoja seca", {0.33f, 0.24f, 0.12f}, 0.8f).leaf = true;
    set(mLeaf, "hoja", {0.075f, 0.155f, 0.038f}, 0.5f).leaf = true;
    set(mHedge, "seto", {0.06f, 0.13f, 0.032f}, 0.55f).leaf = true;
    set(mPetal, "flor", {0.72f, 0.07f, 0.30f}, 0.7f, 0, kTinted, 5).leaf = true;
    set(mPole, "poste", {0.30f, 0.31f, 0.32f}, 0.42f, 0.85f);
    set(mPaintWhite, "pintura blanca", {0.66f, 0.66f, 0.64f}, 0.55f, 0, kGround, 20);
    set(mPaintYellow, "pintura amarilla", {0.72f, 0.46f, 0.06f}, 0.55f, 0, kGround, 20);
    const struct { Mat m; const char* n; Vec3 c; } neon[] = {{mNeonPink, "neon rosa", {1.0f, 0.10f, 0.42f}}, {mNeonCyan, "neon turquesa", {0.05f, 0.75f, 1.0f}},
        {mNeonAmber, "neon ambar", {1.0f, 0.42f, 0.06f}}, {mNeonGreen, "neon verde", {0.10f, 1.0f, 0.38f}}, {mNeonViolet, "neon violeta", {0.50f, 0.14f, 1.0f}}, {mNeonWhite, "neon blanco", {1.0f, 0.88f, 0.72f}}};
    for (const auto& n : neon) set(n.m, n.n, n.c * 0.35f + Vec3(0.12f, 0.12f, 0.12f), 0.3f, 0, kNeon, 1).emission = n.c * 9.0f;
    set(mLamp, "luz de farola", {0.8f, 0.8f, 0.78f}, 0.4f, 0, kNeon, 1).emission = Vec3(1.0f, 0.66f, 0.36f) * 30.0f;
    set(mBeacon, "baliza", {0.4f, 0.03f, 0.02f}, 0.4f, 0, kNeon, 1).emission = Vec3(1.0f, 0.05f, 0.03f) * 14.0f;
    set(mSignal, "luz de color", {0.05f, 0.05f, 0.05f}, 0.3f, 0, kLight).emission = Vec3(1, 1, 1);
    set(mCarPaint, "pintura de coche", {1, 1, 1}, 0.05f, 0, kPaint);
    set(mCarGlass, "luna de coche", {0.012f, 0.014f, 0.016f}, 0.02f);
    set(mTyre, "neumatico", {0.022f, 0.022f, 0.023f}, 0.85f);
    set(mRim, "llanta", {0.58f, 0.59f, 0.61f}, 0.25f, 1);
    set(mPlastic, "plastico", {0.03f, 0.031f, 0.033f}, 0.6f);
    set(mCarDark, "bajos", {0.012f, 0.012f, 0.012f}, 0.9f);
    set(mPlate, "matricula", {0.72f, 0.73f, 0.72f}, 0.5f);
    set(mOptic, "optica", {0.82f, 0.84f, 0.86f}, 0.12f, 1);
    set(mRearOptic, "piloto", {0.24f, 0.010f, 0.010f}, 0.10f);
    set(mBlades, "briznas", {0.12f, 0.125f, 0.040f}, 0.6f, 0, kBlades).leaf = true;
    set(mMural, "mural", {1, 1, 1}, 0.7f, 0, kMural, 0);
    set(mGraffiti, "grafiti", {1, 1, 1}, 0.7f, 0, kMural, 1);
    set(mPoster, "carteles", {1, 1, 1}, 0.6f, 0, kMural, 2);
    set(mSign, "chapa de senal", {1, 1, 1}, 0.35f, 0, kMural, 3);
    set(mLeafLitter, "hojarasca", {0.24f, 0.15f, 0.06f}, 0.8f).leaf = true;
    set(mPaper, "papel", {0.70f, 0.69f, 0.65f}, 0.8f);
    set(mNewsBox, "expendedor", {1, 1, 1}, 0.35f, 0, kPaint);
    set(mMailBox, "buzon", {0.025f, 0.06f, 0.20f}, 0.35f);
    set(mSignLight, "reflectante", {0.85f, 0.42f, 0.03f}, 0.25f);
    set(mCone, "cono", {0.85f, 0.17f, 0.02f}, 0.45f);
    set(mWood, "madera", {0.36f, 0.22f, 0.12f}, 0.65f);
    set(mCanvas, "lona", {0.85f, 0.85f, 0.85f}, 0.85f, 0, kTinted, 6);
    set(mTileRoof, "tejado", {0.42f, 0.17f, 0.09f}, 0.8f, 0, kTinted, 4);
    set(mCanvasWhite, "lona blanca", {0.82f, 0.81f, 0.78f}, 0.85f);
    set(mTile, "azulejo", {0.70f, 0.78f, 0.76f}, 0.18f);
    set(mGroundKerb, "hormigon de bordillo", {0.40f, 0.39f, 0.365f}, 0.85f, 0, kGround, 6);
    set(mTactile, "losa tactil", {0.62f, 0.36f, 0.04f}, 0.7f);
    // Suelos: param dice cuál es y el shader pone la textura en metros del mundo, con sus manchas y charcos.
    surface(set(mGroundRoad, "asfalto", {0.62f, 0.62f, 0.64f}, 1, 0, kGround, 0), "asphalt_02");
    surface(set(mGroundWalk, "acera", {0.92f, 0.90f, 0.87f}, 1, 0, kGround, 1), "grey_plaster_02");
    surface(set(mGroundSand, "arena", {1.75f, 1.72f, 1.66f}, 1, 0, kGround, 2), "coast_sand_01");
    set(mGroundGrass, "cesped", {0.062f, 0.090f, 0.026f}, 0.9f, 0, kGround, 3);
    surface(set(mGroundBrick, "adoquin", {1.0f, 0.95f, 0.90f}, 1, 0, kGround, 4), "square_brick_paving");
    surface(set(mGroundRoof, "azotea", {0.60f, 0.60f, 0.59f}, 1, 0, kGround, 5), "grey_plaster_02");
    set(mGroundSea, "mar", {0.004f, 0.03f, 0.035f}, 0.03f, 0, kSea);
    // Las superficies con relieve, que el shader busca por su número (rt/city.glsl). La altura viaja en el hueco de la emisión.
    const char* const kRelief[kCityReliefs] = {"road_damaged_2", "worn_asphalt", "asphalt_07", "brushed_concrete_03", "square_concrete_pavers", "red_brick_pavers", "white_stucco", "white_rough_plaster",
        "worn_cracked_plaster", "painted_brick", "red_bricks_02", "concrete_block_wall", "clay_roof_tiles_02", "rectangular_facade_tiles_02", "asphalt_02", "square_brick_paving",
        "gravel_embedded_concrete", "brick_pavement_02", "leafy_grass", "sparse_grass", "concrete_pavement", "coral_fort_wall_01"};
    for (int i = 0; i < kCityReliefs; ++i) {
        Mesh::Material& x = m[size_t(mCount) + size_t(i)];
        x.name = std::string("relieve ") + kRelief[i];
        x.kd = Vec3(1, 1, 1);
        x.pbr = true;
        x.reflectivity = 0;
        surface(x, kRelief[i]);
        x.emissiveTextureData = readFile(folder + "/" + kRelief[i] + "/Displacement.jpg");
    }
    for (Mesh::Material& x : m)
        if (!x.normalTextureData.empty()) x.normalScale = 1.0f;
        else x.normalScale = 0.0f;
    return m;
}

// ---------------------------------------------------------------- azar con semilla

struct Dice {
    uint32_t s;
    float operator()() { return hash01(s++); }
    float operator()(float a, float b) { return a + (b - a) * (*this)(); }
    int pick(int n) { return std::min(int((*this)() * float(n)), n - 1); }
    bool chance(float p) { return (*this)() < p; }
};

// ---------------------------------------------------------------- fachadas

// Una pared: esquina de abajo a la izquierda, hacia dónde va y hacia dónde mira.
struct Wall {
    Vec3 o, right;
    float width;
    Vec3 out() const { return cross(right, Y); }
};

struct WindowStyle {
    float w = 1.5f, h = 1.5f, sill = 0.95f, depth = 0.27f;
    int frame = mFrameWhite, glass = mWindow;
    int bars = 1; // montantes verticales
    bool ledge = true;
};

// Un hueco con su derrame, marco, vidrio y alféizar. (u, v): la esquina de abajo a la izquierda, en la pared. room: en
// qué habitación cae y por dónde, para el shader: u cuenta vanos y v, plantas.
void windowAt(MeshBuilder& b, const Wall& w, float u, float v, const WindowStyle& s, float bay, float floorH, int wallMat, float roomU, float roomV) {
    const Vec3 R = w.right, N = w.out(), p = w.o + R * u + Y * v;
    const float d = s.depth, f = 0.055f;
    b.quad(p, p + Y * s.h, p + Y * s.h - N * d, p - N * d, wallMat, 0, 0, s.h * 0.5f, d);                         // jambas
    b.quad(p + R * s.w - N * d, p + R * s.w - N * d + Y * s.h, p + R * s.w + Y * s.h, p + R * s.w, wallMat, 0, 0, s.h * 0.5f, d);
    b.quad(p + Y * s.h, p + Y * s.h + R * s.w, p + Y * s.h + R * s.w - N * d, p + Y * s.h - N * d, wallMat, 0, 0, s.w * 0.5f, d);
    const Vec3 g = p - N * (d - 0.02f);
    // El vidrio entero, y el marco por delante.
    b.quad(g, g + R * s.w, g + R * s.w + Y * s.h, g + Y * s.h, s.glass, roomU, roomV, roomU + s.w / bay, roomV + s.h / floorH);
    const auto bar = [&](float x0, float y0, float x1, float y1) {
        const Vec3 q = g + N * 0.045f + R * x0 + Y * y0;
        const float bw = x1 - x0, bh = y1 - y0;
        b.quad(q, q + R * bw, q + R * bw + Y * bh, q + Y * bh, s.frame, 0, 0, bw, bh);
        if (bh > bw) {
            b.quad(q - N * 0.045f, q, q + Y * bh, q + Y * bh - N * 0.045f, s.frame, 0, 0, 0.05f, bh);
            b.quad(q + R * bw, q + R * bw - N * 0.045f, q + R * bw - N * 0.045f + Y * bh, q + R * bw + Y * bh, s.frame, 0, 0, 0.05f, bh);
        }
    };
    bar(0, 0, f, s.h);
    bar(s.w - f, 0, s.w, s.h);
    bar(f, 0, s.w - f, f);
    bar(f, s.h - f, s.w - f, s.h);
    for (int k = 1; k <= s.bars; ++k) {
        const float x = s.w * float(k) / float(s.bars + 1);
        bar(x - 0.5f * f, f, x + 0.5f * f, s.h - f);
    }
    if (s.ledge) { // alféizar
        const Vec3 q = p - R * 0.06f - Y * 0.07f;
        const float lw = s.w + 0.12f, o = 0.13f;
        b.quad(q + N * o, q + N * o + R * lw, q + N * o + R * lw + Y * 0.07f, q + N * o + Y * 0.07f, mTrim, 0, 0, lw, 0.07f);
        b.quad(q + N * o + Y * 0.07f, q + N * o + R * lw + Y * 0.07f, q + R * lw + Y * 0.07f - N * d, q + Y * 0.07f - N * d, mTrim, 0, 0, lw, o);
        b.quad(q + R * lw + N * 0, q + R * lw + Y * 0.07f, q + R * lw + N * o + Y * 0.07f, q + R * lw + N * o, mTrim, 0, 0, 0.07f, o);
        b.quad(q, q + N * o, q + N * o + Y * 0.07f, q + Y * 0.07f, mTrim, 0, 0, o, 0.07f);
    }
}

// Una planta de pared con una fila de ventanas iguales, centradas en sus vanos.
void windowRow(MeshBuilder& b, const Wall& w, float y0, float floorH, int bays, const WindowStyle& s, int wallMat, int floorIndex, float tile = 2.0f) {
    const Vec3 R = w.right;
    const float bay = w.width / float(bays), pier = 0.5f * (bay - s.w), v = y0 + s.sill;
    b.panel(w.o + Y * y0, R, Y, w.width, s.sill, wallMat, tile);
    b.panel(w.o + Y * (v + s.h), R, Y, w.width, floorH - s.sill - s.h, wallMat, tile);
    for (int k = 0; k < bays; ++k) {
        const float x = bay * float(k);
        b.panel(w.o + R * x + Y * v, R, Y, pier, s.h, wallMat, tile);
        b.panel(w.o + R * (x + pier + s.w) + Y * v, R, Y, pier, s.h, wallMat, tile);
        windowAt(b, w, x + pier, v, s, bay, floorH, wallMat, float(k) + pier / bay, float(floorIndex) + s.sill / floorH);
    }
}

// Las cuatro paredes de una planta rectangular: frente (z = z1), derecha, fondo e izquierda.
std::vector<Wall> fourWalls(float x0, float x1, float z0, float z1) {
    return {{Vec3(x0, 0, z1), X, x1 - x0}, {Vec3(x1, 0, z1), -Z, z1 - z0}, {Vec3(x1, 0, z0), -X, x1 - x0}, {Vec3(x0, 0, z0), Z, z1 - z0}};
}

// Azotea: suelo hundido y peto.
void roof(MeshBuilder& b, float x0, float x1, float z0, float z1, float y, float parapet, int wallMat) {
    const float t = 0.22f;
    b.panel(Vec3(x0, y, z1), X, -Z, x1 - x0, z1 - z0, mGroundRoof, 3);
    if (parapet <= 0) return;
    b.box(Vec3(x0, y, z1 - t), Vec3(x1, y + parapet, z1), wallMat, 2, 16 | 32);
    b.box(Vec3(x0, y, z0), Vec3(x1, y + parapet, z0 + t), wallMat, 2, 16 | 32);
    b.box(Vec3(x0, y, z0), Vec3(x0 + t, y + parapet, z1), wallMat, 2, 1 | 2);
    b.box(Vec3(x1 - t, y, z0), Vec3(x1, y + parapet, z1), wallMat, 2, 1 | 2);
    const float c = 0.05f, h = y + parapet; // albardilla
    b.box(Vec3(x0 - c, h, z1 - t - c), Vec3(x1 + c, h + 0.08f, z1 + c), mTrim);
    b.box(Vec3(x0 - c, h, z0 - c), Vec3(x1 + c, h + 0.08f, z0 + t + c), mTrim);
    b.box(Vec3(x0 - c, h, z0 + t), Vec3(x0 + t + c, h + 0.08f, z1 - t), mTrim);
    b.box(Vec3(x1 - t - c, h, z0 + t), Vec3(x1 + c, h + 0.08f, z1 - t), mTrim);
}

// ---------------------------------------------------------------- letras de neón

// Trazos en una caja de 0.7 x 1.
const std::map<char, std::vector<std::vector<Vec3>>>& glyphs() {
    const auto P = [](float x, float y) { return Vec3(x, y, 0); };
    static const std::map<char, std::vector<std::vector<Vec3>>> g = {
        {'A', {{P(0, 0), P(.32f, 1), P(.64f, 0)}, {P(.12f, .36f), P(.52f, .36f)}}},
        {'B', {{P(0, 0), P(0, 1), P(.4f, 1), P(.55f, .87f), P(.55f, .66f), P(.4f, .53f), P(0, .53f)}, {P(.4f, .53f), P(.6f, .4f), P(.6f, .14f), P(.42f, 0), P(0, 0)}}},
        {'C', {{P(.6f, .82f), P(.45f, .98f), P(.2f, .98f), P(.02f, .78f), P(.02f, .22f), P(.2f, .02f), P(.45f, .02f), P(.6f, .18f)}}},
        {'D', {{P(0, 0), P(0, 1), P(.36f, 1), P(.6f, .76f), P(.6f, .24f), P(.36f, 0), P(0, 0)}}},
        {'E', {{P(.55f, 0), P(0, 0), P(0, 1), P(.55f, 1)}, {P(0, .52f), P(.45f, .52f)}}},
        {'F', {{P(0, 0), P(0, 1), P(.55f, 1)}, {P(0, .52f), P(.45f, .52f)}}},
        {'G', {{P(.6f, .82f), P(.45f, .98f), P(.2f, .98f), P(.02f, .78f), P(.02f, .22f), P(.2f, .02f), P(.45f, .02f), P(.6f, .2f), P(.6f, .46f), P(.36f, .46f)}}},
        {'H', {{P(0, 0), P(0, 1)}, {P(.6f, 0), P(.6f, 1)}, {P(0, .5f), P(.6f, .5f)}}},
        {'I', {{P(.3f, 0), P(.3f, 1)}}},
        {'L', {{P(0, 1), P(0, 0), P(.52f, 0)}}},
        {'M', {{P(0, 0), P(0, 1), P(.33f, .4f), P(.66f, 1), P(.66f, 0)}}},
        {'N', {{P(0, 0), P(0, 1), P(.6f, 0), P(.6f, 1)}}},
        {'O', {{P(.2f, .98f), P(.42f, .98f), P(.6f, .78f), P(.6f, .22f), P(.42f, .02f), P(.2f, .02f), P(.02f, .22f), P(.02f, .78f), P(.2f, .98f)}}},
        {'P', {{P(0, 0), P(0, 1), P(.42f, 1), P(.58f, .86f), P(.58f, .6f), P(.42f, .46f), P(0, .46f)}}},
        {'R', {{P(0, 0), P(0, 1), P(.42f, 1), P(.58f, .86f), P(.58f, .62f), P(.42f, .48f), P(0, .48f)}, {P(.3f, .48f), P(.6f, 0)}}},
        {'S', {{P(.57f, .84f), P(.42f, .98f), P(.17f, .98f), P(.03f, .84f), P(.03f, .66f), P(.17f, .53f), P(.43f, .48f), P(.58f, .35f), P(.58f, .16f), P(.43f, .02f), P(.16f, .02f), P(.02f, .16f)}}},
        {'T', {{P(0, 1), P(.6f, 1)}, {P(.3f, 1), P(.3f, 0)}}},
        {'U', {{P(0, 1), P(0, .22f), P(.18f, .02f), P(.42f, .02f), P(.6f, .22f), P(.6f, 1)}}},
        {'V', {{P(0, 1), P(.3f, 0), P(.6f, 1)}}},
        {'X', {{P(0, 0), P(.6f, 1)}, {P(0, 1), P(.6f, 0)}}},
        {'Y', {{P(0, 1), P(.3f, .5f), P(.6f, 1)}, {P(.3f, .5f), P(.3f, 0)}}},
        {'Z', {{P(0, 1), P(.58f, 1), P(0, 0), P(.58f, 0)}}}};
    return g;
}

// at: abajo en el centro. vertical: una letra debajo de otra.
void neonText(MeshBuilder& b, const std::string& text, const Vec3& at, const Vec3& right, float size, int mat, bool vertical) {
    const Vec3 out = cross(right, Y);
    const float advance = 0.92f * size;
    const float total = advance * float(text.size()) - 0.22f * size;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto it = glyphs().find(text[i]);
        if (it == glyphs().end()) continue;
        const Vec3 o = vertical ? at - right * (0.32f * size) + Y * (1.25f * size * float(text.size() - 1 - i))
                                : at + right * (advance * float(i) - 0.5f * total);
        for (const auto& stroke : it->second) {
            std::vector<Vec3> path;
            for (const Vec3& p : stroke) path.push_back(o + right * (p.x * size) + Y * (p.y * size) + out * 0.10f);
            b.tube(path, std::max(0.018f, 0.030f * size), 6, mat);
        }
    }
}

const char* kNames[] = {"MAREA", "OASIS", "BAHIA", "PALMA", "LUNA", "CORAL", "BRISA", "TROPICO", "ESTRELLA", "SIRENA", "ARENA", "DELFIN"};
const char* kShopNames[] = {"BAR", "DINER", "CAFE", "CLUB", "TACOS", "PIZZA", "MOTEL", "DISCO", "SURF", "ZUMOS", "TATTOO", "BAILE"};
const int kNeonColors[] = {mNeonPink, mNeonCyan, mNeonAmber, mNeonGreen, mNeonViolet, mNeonWhite};

// ---------------------------------------------------------------- edificios

struct Built {
    MeshBuilder b;
    int floors = 0;
    std::vector<Vec3> lamps;
    std::vector<CityHook> hooks;
    Vec3 lampColor{1.0f, 0.62f, 0.34f};
    float w = 0, d = 0; // solar que ocupa
};

// Planta baja de comercio: escaparates entre pilares, puerta y zócalo.
void shopFront(MeshBuilder& b, const Wall& w, float h, int bays, Dice& dice, int wallMat) {
    const Vec3 R = w.right, N = w.out();
    const float bay = w.width / float(bays);
    b.panel(w.o + Y * (h - 0.75f), R, Y, w.width, 0.75f, wallMat, 2);
    const int door = dice.pick(bays);
    { // cornisa sobre los escaparates
        const Vec3 p = w.o + Y * (h - 0.16f);
        const float o1 = 0.16f, o2 = 0.26f;
        b.quad(p + N * o1, p + N * o1 + R * w.width, p + N * o2 + R * w.width + Y * 0.10f, p + N * o2 + Y * 0.10f, mTrim, 0, 0, w.width, 0.1f);
        b.quad(p, p + R * w.width, p + R * w.width + N * o1, p + N * o1, mTrim, 0, 0, w.width, o1);
        b.quad(p + N * o2 + Y * 0.10f, p + N * o2 + Y * 0.10f + R * w.width, p + N * o2 + Y * 0.17f + R * w.width, p + N * o2 + Y * 0.17f, mTrim, 0, 0, w.width, 0.07f);
        b.quad(p + N * o2 + Y * 0.17f, p + N * o2 + Y * 0.17f + R * w.width, p + Y * 0.17f + R * w.width, p + Y * 0.17f, mTrim, 0, 0, w.width, o2);
    }
    for (int k = 0; k < bays; ++k) {
        const float x = bay * float(k), pier = 0.24f;
        b.panel(w.o + R * x, R, Y, pier, h - 0.75f, wallMat, 2);
        b.panel(w.o + R * (x + bay - pier), R, Y, pier, h - 0.75f, wallMat, 2);
        // Pilastra entre escaparates, con su basa y su capitel, de quince centímetros de vuelo.
        for (int e = 0; e < 2; ++e) {
            const float c = e ? x + bay : x, u0 = std::max(0.0f, c - 0.20f), u1 = std::min(w.width, c + 0.20f);
            if (e == 0 && k > 0) continue; // (la comparte con el vano anterior)
            const auto slab = [&](float a0, float a1, float y0, float y1, float o) {
                const Vec3 p = w.o + R * a0 + Y * y0 + N * o;
                const float pw = a1 - a0, ph = y1 - y0;
                b.quad(p, p + R * pw, p + R * pw + Y * ph, p + Y * ph, wallMat, 0, 0, pw * 0.5f, ph * 0.5f);
                b.quad(p - N * o, p, p + Y * ph, p + Y * ph - N * o, wallMat, 0, 0, o, ph * 0.5f);
                b.quad(p + R * pw, p + R * pw - N * o, p + R * pw - N * o + Y * ph, p + R * pw + Y * ph, wallMat, 0, 0, o, ph * 0.5f);
                b.quad(p + Y * ph, p + R * pw + Y * ph, p + R * pw + Y * ph - N * o, p + Y * ph - N * o, wallMat, 0, 0, pw * 0.5f, o);
            };
            slab(u0, u1, 0.30f, h - 0.95f, 0.13f);
            slab(std::max(0.0f, u0 - 0.05f), std::min(w.width, u1 + 0.05f), 0, 0.30f, 0.19f);
            slab(std::max(0.0f, u0 - 0.05f), std::min(w.width, u1 + 0.05f), h - 0.95f, h - 0.78f, 0.19f);
        }
        WindowStyle s;
        s.w = bay - 2 * pier;
        s.sill = k == door ? 0.03f : 0.45f;
        s.h = h - 0.75f - s.sill;
        s.depth = k == door ? 0.95f : 0.42f;
        s.frame = mFrame;
        s.glass = mShop;
        s.bars = k == door ? 1 : bay > 4 ? 2 : 1;
        s.ledge = false;
        if (s.sill > 0.1f) b.panel(w.o + R * (x + pier), R, Y, s.w, s.sill, mTile, 1);
        windowAt(b, w, x + pier, s.sill, s, bay, h, wallMat, float(k) + pier / bay + 37.0f, s.sill / h);
        b.quad(w.o + R * (x + pier) + Y * s.sill - N * s.depth, w.o + R * (x + pier + s.w) + Y * s.sill - N * s.depth, w.o + R * (x + pier + s.w) + Y * s.sill,
               w.o + R * (x + pier) + Y * s.sill, mConcrete, 0, 0, s.w, s.depth);
    }
}

void awning(MeshBuilder& b, const Vec3& o, const Vec3& R, float w, float reach, float drop, int mat) {
    const Vec3 N = cross(R, Y), a = o, c = o + N * reach - Y * drop;
    b.quad(c, c + R * w, a + R * w, a, mat, 0, 0, w, reach);
    b.quad(a - Y * 0.02f, a + R * w - Y * 0.02f, c + R * w - Y * 0.02f, c - Y * 0.02f, mat, 0, 0, w, reach);
    b.quad(c - Y * 0.24f, c + R * w - Y * 0.24f, c + R * w, c, mat, 0, 0, w, 0.24f);
    for (float x : {0.0f, w}) {
        const float uv[6] = {0, 0, 1, 0, 1, 1};
        b.triangle(a + R * x, c + R * x, o + R * x - Y * drop, mat, uv);
        b.triangle(a + R * x, o + R * x - Y * drop, c + R * x, mat, uv);
    }
}

// Lo que se acumula en una pared con los años. n: sus vanos (0: medianera ciega), con ventana en el centro de cada uno.
void dressWall(Built& r, Dice& dice, const Wall& W, int n, float h0, float fh, int floors, float top, bool back) {
    MeshBuilder& b = r.b;
    const Vec3 R = W.right, N = W.out();
    const float yaw = std::atan2(N.x, N.z);
    const auto at = [&](float u, float y, float out) { return W.o + R * u + Y * y + N * out; };
    // Una caja pegada a la pared, en sus coordenadas.
    const auto block = [&](float u0, float y0, float u1, float y1, float o0, float o1, int mat) {
        const Vec3 a = at(u0, y0, o1), c = at(u1, y1, o1);
        const float w = u1 - u0, h = y1 - y0, d = o1 - o0;
        b.quad(a, a + R * w, c, a + Y * h, mat, 0, 0, w, h);
        b.quad(a - N * d, a, a + Y * h, a + Y * h - N * d, mat, 0, 0, d, h);
        b.quad(a + R * w, a + R * w - N * d, c - N * d, c, mat, 0, 0, d, h);
        b.quad(a + Y * h, c, c - N * d, a + Y * h - N * d, mat, 0, 0, w, d);
        b.quad(a - N * d, a + R * w - N * d, a + R * w, a, mat, 0, 0, w, d);
    };
    const float w = W.width, bay = n > 0 ? w / float(n) : 3.4f;
    const int slots = std::max(1, int(w / bay));
    // Bajantes en las juntas entre vanos.
    const int pipes = 1 + dice.pick(2);
    for (int k = 0; k < pipes; ++k) {
        const float u = std::clamp(bay * float(dice.pick(slots + 1)) + dice(-0.08f, 0.08f), 0.25f, w - 0.25f), rad = dice(0.04f, 0.06f);
        const int mat = dice.chance(0.5f) ? mPole : mFrameWhite;
        b.tube({at(u, top + 0.25f, 0.0f), at(u, top + 0.10f, 0.11f), at(u, 0.35f, 0.11f), at(u + 0.02f, 0.14f, 0.24f)}, rad, 7, mat);
        for (float y = 1.3f; y < top; y += 2.2f) block(u - rad - 0.03f, y, u + rad + 0.03f, y + 0.05f, 0, 0.13f, mat);
        block(u - 0.14f, top - 0.05f, u + 0.14f, top + 0.28f, 0, 0.20f, mat); // cazoleta
    }
    // Forjados marcados, o juntas de dilatación.
    if (n > 0 && dice.chance(0.45f)) for (int f = 0; f < floors - 1; ++f) block(0, h0 + fh * float(f) - 0.10f, w, h0 + fh * float(f) + 0.06f, 0, 0.05f, mPlasterWhite);
    if (dice.chance(0.6f)) block(0, 0, w, dice(0.35f, 1.0f), 0, 0.03f, mConcrete); // zócalo
    // Aires acondicionados bajo las ventanas, con su repisa y su desagüe.
    if (n > 0)
        for (int f = 1; f < floors; ++f)
            for (int k = 0; k < n; ++k) {
                const float u = bay * (float(k) + 0.5f) + dice(-0.2f, 0.2f), y = h0 + fh * float(f - 1);
                if (dice.chance(0.17f)) {
                    r.hooks.push_back({CityKind::Aircon, at(u, y + 0.10f, 0.27f), yaw, 0.85f});
                    for (float q : {-0.3f, 0.3f}) block(u + q - 0.02f, y + 0.04f, u + q + 0.02f, y + 0.10f, 0, 0.45f, mDark);
                    b.tube({at(u + 0.42f, y + 0.4f, 0.12f), at(u + 0.5f, y + 0.3f, 0.03f), at(u + 0.5f, std::max(0.4f, y - dice(1.0f, 5.0f)), 0.03f)}, 0.013f, 5, mFrameWhite);
                } else if (dice.chance(0.10f)) { // de ventana
                    block(u - 0.32f, y + 0.98f, u + 0.32f, y + 1.38f, 0, 0.36f, mMetal);
                    for (int s = 0; s < 6; ++s) block(u - 0.28f, y + 1.02f + 0.055f * float(s), u + 0.28f, y + 1.045f + 0.055f * float(s), 0.36f, 0.366f, mDark);
                }
            }
    // Rejillas de ventilación.
    const int vents = 1 + dice.pick(n > 0 ? 3 : 5);
    for (int k = 0; k < vents; ++k) {
        const float s = dice(0.18f, 0.34f), u = n > 0 ? bay * float(1 + dice.pick(std::max(1, n - 1))) + dice(-0.15f, 0.15f) : dice(0.8f, w - 0.8f), y = dice(2.4f, top - 0.6f);
        if (u < 0.5f || u > w - 0.5f) continue;
        block(u - s, y - s, u + s, y + s, 0, 0.03f, mMetal);
        for (float q = -s + 0.04f; q < s - 0.03f; q += 0.055f) block(u - s + 0.03f, y + q, u + s - 0.03f, y + q + 0.028f, 0.03f, 0.048f, mDark);
    }
    // Contadores con sus tubos, y un cable de lado a lado.
    if (dice.chance(0.8f)) {
        float u = dice(0.8f, std::max(0.9f, w - 2.6f));
        const int boxes = 1 + dice.pick(4);
        for (int k = 0; k < boxes; ++k) {
            const float bw = dice(0.26f, 0.55f), bh = dice(0.35f, 0.80f), y = dice(1.0f, 1.3f);
            block(u, y, u + bw, y + bh, 0, dice(0.12f, 0.22f), dice.chance(0.6f) ? mMetal : mConcrete);
            b.tube({at(u + 0.5f * bw, y + bh, 0.05f), at(u + 0.5f * bw, std::min(top, dice(3.2f, 6.5f)), 0.05f)}, 0.018f, 5, mPole);
            u += bw + 0.08f;
            if (u > w - 0.8f) break;
        }
        std::vector<Vec3> cable;
        const float cy = std::min(top - 0.3f, dice(3.3f, 4.1f)), sag = dice(0.05f, 0.18f);
        const int spans = std::max(2, int(w / 2.4f));
        for (int k = 0; k <= spans * 4; ++k) cable.push_back(at(w * float(k) / float(spans * 4), cy - sag * (0.5f - 0.5f * std::cos(2 * kPi * float(k % 4) / 4)), 0.035f));
        b.tube(cable, 0.011f, 4, mPlastic);
    }
    if (dice.chance(0.5f)) r.hooks.push_back({CityKind::Camera, at(dice.chance(0.5f) ? 0.4f : w - 0.4f, std::min(3.4f, top - 0.5f), 0.02f), yaw, 1});
    // A pie de calle: puerta de servicio, persiana, y lo que alguien ha pintado o pegado.
    float u = dice(1.0f, 2.5f);
    if (back || dice.chance(0.4f)) {
        if (dice.chance(0.6f) && u + 3.2f < w) {
            const float sw = dice(2.4f, 3.2f);
            block(u - 0.10f, 0, u + sw + 0.10f, 3.0f, 0, 0.03f, mConcrete);
            for (int k = 0; k < 28; ++k) b.quad(at(u, 0.1f * float(k), 0.035f), at(u + sw, 0.1f * float(k), 0.035f), at(u + sw, 0.1f * float(k + 1), 0.062f), at(u, 0.1f * float(k + 1), 0.062f), mMetal, 0, 0, sw, 0.1f);
            block(u - 0.05f, 2.8f, u + sw + 0.05f, 3.15f, 0, 0.30f, mMetal);
            u += sw + dice(0.8f, 2.0f);
        }
        if (u + 1.3f < w) {
            block(u - 0.08f, 0, u + 1.03f, 2.2f, 0, 0.05f, mFrame);
            block(u, 0.03f, u + 0.95f, 2.12f, 0.05f, 0.065f, dice.chance(0.5f) ? mDark : mMetal);
            block(u + 0.82f, 1.0f, u + 0.88f, 1.12f, 0.065f, 0.11f, mRim);
            block(u - 0.2f, 0, u + 1.15f, 0.12f, 0, 0.7f, mConcrete);
            block(u + 0.33f, 2.38f, u + 0.62f, 2.52f, 0, 0.16f, mLamp);
            r.lamps.push_back(at(u + 0.47f, 2.30f, 0.45f));
            u += dice(1.8f, 3.0f);
        }
    }
    if (n == 0 && dice.chance(0.42f) && w > 7) { // un mural de lado a lado
        const float m = dice(0.3f, 0.9f), mh = std::min(top - 0.3f, dice(3.6f, 7.0f));
        b.quad(at(m, 0.25f, 0.008f), at(w - m, 0.25f, 0.008f), at(w - m, mh, 0.008f), at(m, mh, 0.008f), mMural, 0, 0, (w - 2 * m) / (mh - 0.25f), 1);
    } else {
        for (int k = 0; k < 2; ++k) if (dice.chance(back ? 0.7f : 0.4f) && u + 3.0f < w) {
            const float gw = dice(1.6f, 3.0f), gh = gw * dice(0.30f, 0.5f), y = dice(0.4f, 1.0f), tag = 10.0f * float(1 + dice.pick(50));
            b.quad(at(u, y, 0.034f), at(u + gw, y, 0.034f), at(u + gw, y + gh, 0.034f), at(u, y + gh, 0.034f), mGraffiti, tag, 0, tag + std::max(2.0f, std::round(gw / (0.62f * gh))), 1);
            u += gw + dice(0.3f, 2.5f);
        }
        if (dice.chance(0.35f) && u + 2.0f < w) for (int k = 0; k < 2 + dice.pick(4) && u + 0.7f < w; ++k, u += 0.64f)
            b.quad(at(u, 0.9f + dice(-0.05f, 0.05f), 0.036f), at(u + 0.6f, 0.9f, 0.036f), at(u + 0.6f, 1.78f, 0.036f), at(u, 1.78f, 0.036f), mPoster, 0, 0, 1, 1);
    }
}

// Escalera de incendios: plataformas de rejilla con barandilla y tramos inclinados.
void fireEscape(MeshBuilder& b, const Wall& W, float u, float h0, float fh, int floors) {
    const Vec3 R = W.right, N = W.out();
    const auto at = [&](float x, float y, float o) { return W.o + R * (u + x) + Y * y + N * o; };
    const float L = 4.4f, D = 1.15f;
    const auto bar = [&](const Vec3& p, const Vec3& q, float r) { b.cylinder(p, q, r, r, 4, mDark); };
    for (int f = 1; f < floors; ++f) {
        const float y = h0 + fh * float(f - 1) + 0.02f;
        for (int k = 0; k <= 22; ++k) bar(at(L * float(k) / 22, y, 0.04f), at(L * float(k) / 22, y, D), 0.012f);
        for (float o : {0.05f, 0.5f * D, D}) bar(at(0, y - 0.02f, o), at(L, y - 0.02f, o), 0.025f);
        for (float h : {0.5f, 1.0f}) {
            bar(at(0, y + h, D), at(L, y + h, D), 0.017f);
            for (float x : {0.0f, L}) bar(at(x, y + h, 0.03f), at(x, y + h, D), 0.017f);
        }
        for (int k = 0; k <= 10; ++k) bar(at(L * float(k) / 10, y, D), at(L * float(k) / 10, y + 1.0f, D), 0.011f);
        for (float x : {0.4f, L - 0.4f}) bar(at(x, y - 0.75f, 0.02f), at(x, y - 0.03f, D), 0.022f); // tornapuntas
        if (f == floors - 1) continue;
        const float x0 = f % 2 ? 0.6f : L - 0.6f, x1 = f % 2 ? L - 1.0f : 1.0f;
        for (float o : {0.25f, 0.80f}) bar(at(x0, y, o), at(x1, y + fh, o), 0.026f);
        for (int k = 1; k < 11; ++k) { const float t = float(k) / 11; const Vec3 p = at(x0 + (x1 - x0) * t, y + fh * t, 0.25f); b.quad(p - R * 0.1f, p + R * 0.1f, p + R * 0.1f + N * 0.55f, p - R * 0.1f + N * 0.55f, mDark, 0, 0, 1, 1); }
    }
    for (float x : {L - 1.0f, L - 0.6f}) bar(at(x, 2.6f, D - 0.1f), at(x, h0 + 1.0f, D - 0.1f), 0.02f); // la de mano
    for (float y = 2.7f; y < h0; y += 0.3f) bar(at(L - 1.0f, y, D - 0.1f), at(L - 0.6f, y, D - 0.1f), 0.012f);
}

// Hotel art déco: tres a cinco plantas en colores pastel, viseras corridas sobre las ventanas, un cuerpo central que
// sobresale con aletas verticales y el rótulo, remate escalonado y neones que dibujan la fachada.
Built decoHotel(int seed) {
    Dice dice{0x51000u + uint32_t(seed) * 997u};
    Built r;
    MeshBuilder& b = r.b;
    const int floors = 3 + dice.pick(3), side = 2 + dice.pick(3);
    const float bay = dice(2.9f, 3.5f), core = dice(3.6f, 5.2f), w = 2 * side * bay + core, d = dice(17, 23), h0 = 4.2f, fh = 3.25f;
    const float x0 = -0.5f * w, x1 = 0.5f * w, H = h0 + fh * float(floors - 1);
    r.w = w;
    r.d = d;
    r.floors = floors;
    const int neon = kNeonColors[dice.pick(5)], neon2 = kNeonColors[dice.pick(6)];
    WindowStyle s;
    s.w = bay * dice(0.55f, 0.78f);
    s.h = dice(1.35f, 1.65f);
    s.bars = 1 + dice.pick(3);
    s.frame = dice.chance(0.5f) ? mFrameWhite : mFrame;
    s.ledge = false;
    const float half = float(side) * bay;
    // Frente: dos alas y el cuerpo central.
    for (int wing = 0; wing < 2; ++wing) {
        const Wall W{Vec3(wing ? x1 - half : x0, 0, 0), X, half};
        shopFront(b, W, h0, side, dice, mPlaster);
        for (int f = 1; f < floors; ++f) {
            const float y = h0 + fh * float(f - 1);
            windowRow(b, W, y, fh, side, s, mPlaster, f + wing * 11);
            // Visera corrida, con canto redondeado a base de dos cajas.
            const float ey = y + s.sill + s.h + 0.10f;
            b.box(Vec3(W.o.x + 0.05f, ey, 0), Vec3(W.o.x + half - 0.05f, ey + 0.13f, 0.74f), mPlasterWhite, 2, 63 & ~16);
            b.box(Vec3(W.o.x + 0.05f, ey + 0.035f, 0.74f), Vec3(W.o.x + half - 0.05f, ey + 0.095f, 0.79f), mPlasterWhite, 2, 63 & ~16);
            if (f == floors - 1 || (f == 1 && dice.chance(0.6f)))
                b.tube({Vec3(W.o.x + 0.10f, ey + 0.065f, 0.815f), Vec3(W.o.x + half - 0.10f, ey + 0.065f, 0.815f)}, 0.020f, 6, neon);
            // Bandas de color.
            b.box(Vec3(W.o.x, y + 0.14f, 0), Vec3(W.o.x + half, y + 0.22f, 0.085f), mTrim, 1, 63 & ~16);
            b.box(Vec3(W.o.x, y + 0.32f, 0), Vec3(W.o.x + half, y + 0.40f, 0.085f), mTrim, 1, 63 & ~16);
        }
    }
    const float cx = 0.5f * core, out = 0.55f, top = H + dice(1.6f, 3.4f);
    {
        // El cuerpo central.
        const Wall front{Vec3(-cx, 0, out), X, core};
        shopFront(b, front, h0, 1, dice, mPlaster);
        WindowStyle c = s;
        c.w = core * 0.42f;
        c.h = 1.9f;
        c.sill = 0.75f;
        for (int f = 1; f < floors; ++f) windowRow(b, front, h0 + fh * float(f - 1), fh, 1, c, mPlaster, f + 23);
        b.panel(Vec3(-cx, H, out), X, Y, core, top - H, mPlaster, 2);
        for (int k = 0; k < 2; ++k) { // sus costados
            const float x = k ? cx : -cx;
            b.panel(k ? Vec3(x, 0, out) : Vec3(x, 0, 0), k ? -Z : Z, Y, out, H, mPlaster, 2);
            b.panel(k ? Vec3(x, H, out) : Vec3(x, H, -2.4f), k ? -Z : Z, Y, out + 2.4f, top - H, mPlaster, 2);
        }
        b.panel(Vec3(cx, H, -2.4f), -X, Y, core, top - H, mPlaster, 2);
        b.panel(Vec3(-cx, top, out), X, -Z, core, out + 2.4f, mTrim, 2);
        // Aletas verticales que suben por encima del remate.
        const int fins = 2 + dice.pick(2);
        for (int k = 0; k < fins; ++k)
            for (int m = -1; m <= 1; m += 2) {
                const float x = float(m) * (cx - 0.14f - 0.26f * float(k)), ft = top + 0.55f - 0.22f * float(k);
                b.box(Vec3(x - 0.06f, h0 - 0.2f, out), Vec3(x + 0.06f, ft, out + 0.24f - 0.05f * float(k)), mPlasterWhite, 2, 63 & ~16);
                if (k == 0) b.tube({Vec3(x, h0, out + 0.27f), Vec3(x, ft - 0.1f, out + 0.27f)}, 0.020f, 6, neon2);
            }
    }
    // El rótulo: vertical en una banderola o en horizontal sobre el remate.
    const std::string name = kNames[size_t(dice.pick(int(std::size(kNames))))];
    if (dice.chance(0.55f)) {
        const float size = std::min(1.05f, (top - h0 - 0.6f) / (1.25f * float(name.size())));
        const float hgt = 1.25f * size * float(name.size()) + 0.4f, y = top + 0.7f - hgt;
        b.box(Vec3(-0.13f, y, out), Vec3(0.13f, y + hgt, out + 1.35f), mPlasterWhite, 2, 63 & ~16);
        for (int m = -1; m <= 1; m += 2) neonText(b, name, Vec3(float(m) * 0.13f, y + 0.25f, out + 0.72f), Z * float(-m), size, neon2, true);
        b.tube({Vec3(0.16f, y + 0.05f, out + 1.38f), Vec3(0.16f, y + hgt - 0.05f, out + 1.38f)}, 0.018f, 6, neon);
        b.tube({Vec3(-0.16f, y + 0.05f, out + 1.38f), Vec3(-0.16f, y + hgt - 0.05f, out + 1.38f)}, 0.018f, 6, neon);
    } else {
        neonText(b, name, Vec3(0, top + 0.25f, out - 0.2f), X, dice(0.9f, 1.25f), neon2, false);
        for (float x : {-1.0f, 1.0f}) b.cylinder(Vec3(x, top, out - 0.15f), Vec3(x, top + 1.0f, out - 0.15f), 0.025f, 0.025f, 5, mDark);
    }
    // Remate escalonado, costados y fondo.
    const float step = dice(0.5f, 0.9f);
    b.box(Vec3(-cx - bay, H, -0.45f), Vec3(cx + bay, H + 1.0f + step, 0), mPlaster, 2, 63 & ~4);
    b.box(Vec3(-cx - bay - 0.05f, H + 1.0f + step, -0.5f), Vec3(cx + bay + 0.05f, H + 1.09f + step, 0.05f), mTrim);
    WindowStyle back = s;
    back.w = 1.2f;
    back.h = 1.4f;
    back.ledge = true;
    back.bars = 1;
    const std::vector<Wall> walls = fourWalls(x0, x1, -d, 0);
    for (int k = 1; k < 4; ++k) {
        const int n = std::max(2, int(walls[size_t(k)].width / 3.6f));
        b.panel(walls[size_t(k)].o, walls[size_t(k)].right, Y, walls[size_t(k)].width, h0, mPlaster, 2);
        for (int f = 1; f < floors; ++f) windowRow(b, walls[size_t(k)], h0 + fh * float(f - 1), fh, n, back, mPlaster, f + 31 * k);
        dressWall(r, dice, walls[size_t(k)], n, h0, fh, floors, H, k == 2);
    }
    roof(b, x0, x1, -d, 0, H, 1.0f, mPlaster);
    // Porche con toldo y su tira de luz.
    awning(b, Vec3(x0 + 0.2f, h0 - 0.35f, 0), X, half - 0.4f, 2.4f, 0.7f, mAwning);
    awning(b, Vec3(x1 - half + 0.2f, h0 - 0.35f, 0), X, half - 0.4f, 2.4f, 0.7f, mAwning);
    b.box(Vec3(-cx - 0.3f, h0 - 0.42f, out), Vec3(cx + 0.3f, h0 - 0.16f, out + 2.2f), mPlasterWhite, 2);
    b.tube({Vec3(-cx - 0.3f, h0 - 0.29f, out + 2.24f), Vec3(cx + 0.3f, h0 - 0.29f, out + 2.24f)}, 0.022f, 6, neon);
    r.lamps = {Vec3(0, h0 - 0.55f, out + 1.2f), Vec3(x0 + 0.5f * half, h0 - 0.75f, 1.3f), Vec3(x1 - 0.5f * half, h0 - 0.75f, 1.3f)};
    return r;
}

// Bloque de pisos con balcones.
Built apartments(int seed) {
    Dice dice{0x62000u + uint32_t(seed) * 1009u};
    Built r;
    MeshBuilder& b = r.b;
    const int floors = 5 + dice.pick(7), bays = 5 + dice.pick(4);
    const float bay = dice(3.3f, 4.0f), w = bay * float(bays), d = dice(15, 20), h0 = 4.0f, fh = 3.05f, H = h0 + fh * float(floors - 1), x0 = -0.5f * w;
    r.w = w;
    r.d = d;
    r.floors = floors;
    const Wall front{Vec3(x0, 0, 0), X, w};
    shopFront(b, front, h0, bays, dice, mPlaster);
    WindowStyle door, win;
    door.w = bay * 0.66f;
    door.h = 2.25f;
    door.sill = 0.06f;
    door.bars = 2;
    door.ledge = false;
    door.frame = win.frame = dice.chance(0.6f) ? mFrameWhite : mFrame;
    win.w = 1.35f;
    win.h = 1.45f;
    const int pattern = dice.pick(3), wallMat = dice.chance(0.25f) ? mBrick : mPlaster;
    const float reach = dice(1.15f, 1.6f);
    for (int f = 1; f < floors; ++f) {
        const float y = h0 + fh * float(f - 1);
        for (int k = 0; k < bays; ++k) {
            const bool balcony = pattern == 0 ? k % 2 == 0 : pattern == 1 ? (k != bays / 2) : (k + f) % 2 == 0;
            const Wall W{front.o + X * (bay * float(k)), X, bay};
            windowRow(b, W, y, fh, 1, balcony ? door : win, wallMat, f + 7 * k);
            if (!balcony) continue;
            const float bx0 = W.o.x + 0.12f, bx1 = W.o.x + bay - 0.12f;
            b.box(Vec3(bx0, y - 0.13f, 0), Vec3(bx1, y + 0.03f, reach), mPlasterWhite, 2, 63 & ~16);
            if (dice.chance(0.5f) || pattern == 1) { // peto de vidrio
                b.quad(Vec3(bx0, y + 0.08f, reach - 0.04f), Vec3(bx1, y + 0.08f, reach - 0.04f), Vec3(bx1, y + 1.02f, reach - 0.04f), Vec3(bx0, y + 1.02f, reach - 0.04f), mGlass, 0, 0, 1, 1);
            } else {
                for (float x = bx0 + 0.06f; x < bx1; x += 0.17f) b.box(Vec3(x - 0.009f, y + 0.03f, reach - 0.05f), Vec3(x + 0.009f, y + 1.0f, reach - 0.032f), mDark, 1, 1 | 2 | 16 | 32);
            }
            b.box(Vec3(bx0, y + 1.0f, reach - 0.075f), Vec3(bx1, y + 1.05f, reach - 0.015f), mDark);
            for (float x : {bx0, bx1 - 0.03f}) {
                b.box(Vec3(x, y + 1.0f, 0), Vec3(x + 0.03f, y + 1.05f, reach), mDark, 1, 63 & ~16);
                b.box(Vec3(x, y + 0.5f, 0), Vec3(x + 0.02f, y + 0.53f, reach), mDark, 1, 63 & ~16);
            }
        }
    }
    const std::vector<Wall> walls = fourWalls(x0, -x0, -d, 0);
    for (int k = 1; k < 4; ++k) {
        const int n = std::max(2, int(walls[size_t(k)].width / 4.2f));
        b.panel(walls[size_t(k)].o, walls[size_t(k)].right, Y, walls[size_t(k)].width, h0, wallMat, 2);
        for (int f = 1; f < floors; ++f) windowRow(b, walls[size_t(k)], h0 + fh * float(f - 1), fh, n, win, wallMat, f + 31 * k);
        dressWall(r, dice, walls[size_t(k)], n, h0, fh, floors, H, k == 2);
        if (k == 2 || dice.chance(0.4f)) fireEscape(b, walls[size_t(k)], 0.5f * walls[size_t(k)].width - 2.2f + dice(-2, 2), h0, fh, floors);
    }
    b.box(Vec3(x0 - 0.05f, h0 - 0.12f, -0.05f), Vec3(-x0 + 0.05f, h0 + 0.06f, 0.16f), mTrim);
    roof(b, x0, -x0, -d, 0, H, 1.0f, wallMat);
    if (dice.chance(0.6f)) {
        const float aw = bay * float(1 + dice.pick(2)) - 0.3f;
        awning(b, Vec3(x0 + bay * float(dice.pick(bays - 1)) + 0.15f, h0 - 0.4f, 0), X, aw, 1.7f, 0.55f, mAwning);
    }
    if (dice.chance(0.5f)) neonText(b, kShopNames[dice.pick(int(std::size(kShopNames)))], Vec3(x0 + bay * 1.5f, h0 - 0.62f, 0.02f), X, 0.48f, kNeonColors[dice.pick(6)], false);
    r.lamps = {Vec3(x0 + 0.25f * w, h0 - 0.7f, 0.8f), Vec3(-x0 - 0.25f * w, h0 - 0.7f, 0.8f)};
    return r;
}

// Torre de viviendas frente al mar: forjados blancos corridos, vidrio de suelo a techo y petos de vidrio.
Built condoTower(int seed) {
    Dice dice{0x73000u + uint32_t(seed) * 1013u};
    Built r;
    MeshBuilder& b = r.b;
    const int floors = 16 + dice.pick(26);
    const float w = dice(22, 34), d = dice(18, 26), h0 = 6.5f, fh = 3.35f, reach = dice(1.4f, 2.0f), x0 = -0.5f * w, x1 = 0.5f * w, z1 = -reach - 1.0f, z0 = z1 - d;
    r.w = w + 2 * reach;
    r.d = d + 2 * reach + 1;
    r.floors = floors;
    for (const Wall& W : fourWalls(x0, x1, z0, z1)) {
        const int n = std::max(3, int(W.width / 5));
        shopFront(b, W, h0, n, dice, mPlasterWhite);
    }
    const int wave = dice.pick(3);
    for (int f = 1; f < floors; ++f) {
        const float y = h0 + fh * float(f - 1);
        // El balcón avanza y retrocede de una planta a otra, y dibuja una onda en la fachada.
        const float k = wave == 0 ? 1.0f : wave == 1 ? 0.72f + 0.28f * std::sin(float(f) * 0.55f) : (f / 3) % 2 ? 1.0f : 0.62f;
        const float o = reach * k;
        b.box(Vec3(x0 - o, y - 0.14f, z0 - o), Vec3(x1 + o, y + 0.12f, z1 + o), mPlasterWhite, 3);
        for (const Wall& W : fourWalls(x0, x1, z0, z1)) {
            const float n = std::round(W.width / 4.2f);
            b.quad(W.o + Y * (y + 0.12f), W.o + W.right * W.width + Y * (y + 0.12f), W.o + W.right * W.width + Y * (y + fh - 0.14f), W.o + Y * (y + fh - 0.14f), mWindow, 0, float(f) + 0.02f, n, float(f) + 0.96f);
            for (int q = 0; q <= int(n); ++q) {
                const Vec3 p = W.o + W.right * (W.width * float(q) / n - 0.04f) + Y * (y + 0.12f) + W.out() * 0.05f;
                b.quad(p, p + W.right * 0.08f, p + W.right * 0.08f + Y * (fh - 0.26f), p + Y * (fh - 0.26f), mFrameWhite, 0, 0, 0.1f, 3);
            }
        }
        for (const Wall& W : fourWalls(x0 - o + 0.06f, x1 + o - 0.06f, z0 - o + 0.06f, z1 + o - 0.06f)) {
            const Vec3 p = W.o + Y * (y + 0.12f);
            b.quad(p, p + W.right * W.width, p + W.right * W.width + Y * 1.02f, p + Y * 1.02f, mGlass, 0, 0, 1, 1);
            const Vec3 q = p + Y * 1.02f + W.out() * 0.02f;
            b.quad(q, q + W.right * W.width, q + W.right * W.width + Y * 0.045f, q + Y * 0.045f, mMetal, 0, 0, 1, 1);
        }
    }
    const float H = h0 + fh * float(floors - 1);
    b.box(Vec3(x0 - reach, H - 0.14f, z0 - reach), Vec3(x1 + reach, H + 0.3f, z1 + reach), mPlasterWhite, 3);
    b.panel(Vec3(x0 - reach, H + 0.301f, z1 + reach), X, -Z, w + 2 * reach, d + 2 * reach, mGroundRoof, 3);
    b.box(Vec3(x0 * 0.55f, H + 0.3f, 0.5f * (z0 + z1) - 0.22f * d), Vec3(x1 * 0.55f, H + 5.0f, 0.5f * (z0 + z1) + 0.22f * d), mPlasterWhite, 3);
    b.tube({Vec3(x0 - reach, H + 0.1f, z1 + reach + 0.03f), Vec3(x1 + reach, H + 0.1f, z1 + reach + 0.03f)}, 0.05f, 6, dice.chance(0.5f) ? mNeonCyan : mNeonWhite);
    b.cylinder(Vec3(0, H + 5.0f, 0.5f * (z0 + z1)), Vec3(0, H + 9.0f, 0.5f * (z0 + z1)), 0.09f, 0.04f, 6, mDark);
    b.cylinder(Vec3(0, H + 9.0f, 0.5f * (z0 + z1)), Vec3(0, H + 9.35f, 0.5f * (z0 + z1)), 0.18f, 0.18f, 8, mBeacon, true);
    r.lamps = {Vec3(x0 * 0.5f, 5.0f, z1 + 1.0f), Vec3(x1 * 0.5f, 5.0f, z1 + 1.0f)};
    return r;
}

// Rascacielos de oficinas: muro cortina (los montantes y las habitaciones los dibuja el shader) en uno a tres
// volúmenes que se retranquean, con basamento y coronación.
Built officeTower(int seed) {
    Dice dice{0x84000u + uint32_t(seed) * 1019u};
    Built r;
    MeshBuilder& b = r.b;
    const float fh = 3.9f, panelW = 1.5f, h0 = 7.8f;
    float w = std::round(dice(26, 42) / panelW) * panelW, d = std::round(dice(24, 36) / panelW) * panelW;
    r.w = w + 2;
    r.d = d + 2;
    const int parts = 1 + dice.pick(3);
    const int total = 22 + dice.pick(36);
    r.floors = total;
    const float zc = -0.5f * d - 1;
    for (const Wall& W : fourWalls(-0.5f * w, 0.5f * w, zc - 0.5f * d, zc + 0.5f * d)) shopFront(b, W, h0, std::max(4, int(W.width / 6)), dice, mConcrete);
    b.box(Vec3(-0.5f * w - 0.6f, h0 - 0.1f, zc - 0.5f * d - 0.6f), Vec3(0.5f * w + 0.6f, h0 + 0.35f, zc + 0.5f * d + 0.6f), mTrim);
    float y = h0;
    int floor = 1;
    for (int k = 0; k < parts; ++k) {
        const int n = k == parts - 1 ? total - floor : int(float(total) * dice(0.35f, 0.55f) / float(parts > 2 ? 1.4f : 1));
        const float h = fh * float(std::max(n, 3));
        for (const Wall& W : fourWalls(-0.5f * w, 0.5f * w, zc - 0.5f * d, zc + 0.5f * d))
            b.quad(W.o + Y * y, W.o + W.right * W.width + Y * y, W.o + W.right * W.width + Y * (y + h), W.o + Y * (y + h), mCurtain, float(k * 60), float(floor), float(k * 60) + W.width / panelW, float(floor) + h / fh);
        if (dice.chance(0.5f)) // costillas verticales
            for (const Wall& W : fourWalls(-0.5f * w, 0.5f * w, zc - 0.5f * d, zc + 0.5f * d))
                for (float x = 0; x <= W.width + 0.01f; x += panelW * 3) {
                    const Vec3 p = W.o + W.right * (x - 0.09f) + Y * y, N = W.out() * 0.38f;
                    b.quad(p + N, p + N + W.right * 0.18f, p + N + W.right * 0.18f + Y * h, p + N + Y * h, mMetal, 0, 0, 0.2f, h);
                    b.quad(p, p + N, p + N + Y * h, p + Y * h, mMetal, 0, 0, 0.4f, h);
                    b.quad(p + N + W.right * 0.18f, p + W.right * 0.18f, p + W.right * 0.18f + Y * h, p + N + W.right * 0.18f + Y * h, mMetal, 0, 0, 0.4f, h);
                }
        y += h;
        floor += int(h / fh);
        b.box(Vec3(-0.5f * w - 0.12f, y, zc - 0.5f * d - 0.12f), Vec3(0.5f * w + 0.12f, y + 1.3f, zc + 0.5f * d + 0.12f), mMetal, 3, 63 & ~8);
        b.panel(Vec3(-0.5f * w - 0.12f, y + 1.0f, zc + 0.5f * d + 0.12f), X, -Z, w + 0.24f, d + 0.24f, mGroundRoof, 3);
        w = std::round(w * dice(0.62f, 0.86f) / panelW) * panelW;
        d = std::round(d * dice(0.62f, 0.86f) / panelW) * panelW;
    }
    b.box(Vec3(-0.25f * w, y + 1, zc - 0.25f * d), Vec3(0.25f * w, y + 6, zc + 0.25f * d), mConcrete, 3);
    const float mast = dice(8, 26);
    b.cylinder(Vec3(0, y + 6, zc), Vec3(0, y + 6 + mast, zc), 0.28f, 0.07f, 8, mMetal);
    b.cylinder(Vec3(0, y + 6 + mast, zc), Vec3(0, y + 6.5f + mast, zc), 0.25f, 0.25f, 8, mBeacon, true);
    r.lamps = {Vec3(-0.3f * r.w, 5.5f, 0.5f), Vec3(0.3f * r.w, 5.5f, 0.5f)};
    return r;
}

// Local de una o dos plantas: escaparates, toldo, rótulo grande y cartel.
Built shop(int seed) {
    Dice dice{0x95000u + uint32_t(seed) * 1021u};
    Built r;
    MeshBuilder& b = r.b;
    const int bays = 2 + dice.pick(4), floors = 1 + dice.pick(2);
    const float bay = dice(3.6f, 4.8f), w = bay * float(bays), d = dice(13, 19), h0 = 4.3f, x0 = -0.5f * w, H = h0 + 3.3f * float(floors - 1);
    r.w = w;
    r.d = d;
    r.floors = floors;
    const int wallMat = dice.chance(0.35f) ? mBrick : mPlaster;
    shopFront(b, {Vec3(x0, 0, 0), X, w}, h0, bays, dice, wallMat);
    WindowStyle s;
    s.w = bay * 0.6f;
    s.h = 1.6f;
    s.bars = 2;
    if (floors > 1) windowRow(b, {Vec3(x0, 0, 0), X, w}, h0, 3.3f, bays, s, wallMat, 1);
    const std::vector<Wall> walls = fourWalls(x0, -x0, -d, 0);
    const float parapet = dice(0.9f, 1.8f);
    for (int k = 1; k < 4; ++k) {
        const Wall& S = walls[size_t(k)];
        const bool windows = floors > 1 && dice.chance(0.6f);
        const int n = std::max(2, int(S.width / 4.4f));
        WindowStyle small;
        small.w = 0.9f;
        small.h = 1.1f;
        small.sill = 1.2f;
        b.panel(S.o, S.right, Y, S.width, h0, wallMat, 2);
        if (windows) windowRow(b, S, h0, 3.3f, n, small, wallMat, 3 + 31 * k);
        else if (floors > 1) b.panel(S.o + Y * h0, S.right, Y, S.width, 3.3f, wallMat, 2);
        dressWall(r, dice, S, windows ? n : 0, h0, 3.3f, floors, H, k == 2);
    }
    roof(b, x0, -x0, -d, 0, H, parapet, wallMat);
    const int neon = kNeonColors[dice.pick(6)], neon2 = kNeonColors[dice.pick(6)];
    awning(b, Vec3(x0 + 0.1f, h0 - 0.75f, 0), X, w - 0.2f, dice(1.4f, 2.2f), 0.6f, mAwning);
    const std::string name = kShopNames[dice.pick(int(std::size(kShopNames)))];
    const float size = std::min(1.0f, 0.75f * w / float(name.size()));
    b.box(Vec3(-0.5f * size * float(name.size()) - 0.3f, h0 - 0.5f, 0), Vec3(0.5f * size * float(name.size()) + 0.3f, h0 - 0.4f + size + 0.35f, 0.12f), mDark, 1, 63 & ~16);
    neonText(b, name, Vec3(0, h0 - 0.28f, 0.12f), X, size, neon, false);
    b.tube({Vec3(x0 + 0.05f, H + parapet + 0.12f, 0.03f), Vec3(-x0 - 0.05f, H + parapet + 0.12f, 0.03f)}, 0.022f, 6, neon2);
    r.lamps = {Vec3(0, h0 - 0.95f, 0.9f)};
    return r;
}

// Casa baja con porche, para los barrios tranquilos.
Built house(int seed) {
    Dice dice{0xA6000u + uint32_t(seed) * 1031u};
    Built r;
    MeshBuilder& b = r.b;
    const int bays = 3 + dice.pick(2), floors = 1 + dice.pick(2);
    const float bay = dice(3.2f, 3.8f), w = bay * float(bays), d = dice(9, 13), fh = 3.1f, x0 = -0.5f * w, H = fh * float(floors);
    r.w = w + 1.2f;
    r.d = d + 1;
    r.floors = floors;
    WindowStyle s;
    s.w = 1.5f;
    s.h = 1.35f;
    s.bars = 1;
    for (const Wall& W : fourWalls(x0, -x0, -d, 0))
        for (int f = 0; f < floors; ++f) windowRow(b, W, fh * float(f), fh, std::max(2, int(W.width / 3.5f)), s, mPlaster, f + int(W.o.x));
    // Tejado a cuatro aguas.
    const float o = 0.6f, rz = 0.5f * d, top = H + 0.36f * (rz + o), ridge = std::max(0.3f, 0.5f * w - rz);
    const Vec3 a(x0 - o, H, o), c(-x0 + o, H, o), e(-x0 + o, H, -d - o), g(x0 - o, H, -d - o), p(-ridge, top, -rz), q(ridge, top, -rz);
    b.quad(a, c, q, p, mTileRoof, 0, 0, w, rz);
    b.quad(e, g, p, q, mTileRoof, 0, 0, w, rz);
    const float uv[6] = {0, 0, d, 0, 0.5f * d, rz};
    b.triangle(c, e, q, mTileRoof, uv);
    b.triangle(g, a, p, mTileRoof, uv);
    b.box(Vec3(x0 - o, H - 0.14f, -d - o), Vec3(-x0 + o, H, o), mTrim, 1, 63 & ~8);
    // Porche.
    b.box(Vec3(-2.0f, 2.55f, 0), Vec3(2.0f, 2.72f, 2.0f), mTrim);
    for (float x : {-1.85f, 1.85f}) b.box(Vec3(x - 0.09f, 0, 1.75f), Vec3(x + 0.09f, 2.55f, 1.93f), mPlasterWhite, 2);
    b.box(Vec3(-0.5f, 0, -0.02f), Vec3(0.5f, 2.1f, 0.04f), mWood);
    b.box(Vec3(-2.1f, 0, 0), Vec3(2.1f, 0.14f, 2.1f), mConcrete, 2);
    r.lamps = {Vec3(0, 2.35f, 0.9f)};
    return r;
}

// ---------------------------------------------------------------- vegetación

// Palmera: el tronco se curva y se afina, con las cicatrices de las hojas viejas; arriba, dos docenas de hojas que se
// arquean por su peso, cada una con sus foliolos.
void palm(MeshBuilder& b, int seed) {
    Dice dice{0xB7000u + uint32_t(seed) * 1033u};
    const float H = dice(6.5f, 13.5f), lean = dice(0.2f, 1.7f), dirA = dice(0, 2 * kPi);
    const int rings = int(H * 3.2f), sides = 9;
    const Vec3 L(std::cos(dirA), 0, std::sin(dirA));
    const auto axis = [&](float t) { return L * (lean * t * t) + Y * (H * t); };
    const bool royal = dice.chance(0.4f);
    for (int k = 0; k < rings; ++k) {
        const float t0 = float(k) / rings, t1 = float(k + 1) / rings;
        const auto radius = [&](float t) { return (royal ? 0.24f - 0.07f * t + 0.05f * std::sin(t * 3.0f) : 0.17f - 0.05f * t) + 0.10f * std::exp(-t * 22); };
        // Cada anillo sobresale un poco por arriba.
        b.cylinder(axis(t0), axis(t1), radius(t0) * 0.95f, radius(t1) * 1.05f, sides, mBark);
    }
    const Vec3 top = axis(1);
    if (royal) b.cylinder(top - Y * 0.1f, top + Y * 1.0f, 0.15f, 0.10f, 9, mFrond);
    const Vec3 crown = royal ? top + Y * 0.95f : top;
    const int fronds = 20 + dice.pick(9);
    for (int f = 0; f < fronds; ++f) {
        const float age = float(f) / float(fronds); // las viejas, abajo y más caídas
        const float a = 2.39996f * float(f) + dice(-0.2f, 0.2f), rise = 1.25f - 1.75f * age + dice(-0.12f, 0.12f), len = dice(2.3f, 3.3f) * (0.8f + 0.2f * std::sin(age * kPi));
        const int mat = age > 0.90f ? mFrondDry : mFrond, segs = 9;
        Vec3 p = crown, dir = normalize(Vec3(std::cos(a) * std::cos(rise), std::sin(rise), std::sin(a) * std::cos(rise)));
        const Vec3 side = normalize(cross(dir, Y));
        const float twist = dice(-0.4f, 0.4f);
        for (int s = 0; s < segs; ++s) {
            const float t = (float(s) + 0.5f) / segs, step = len / segs;
            dir = normalize(dir - Y * (0.13f + 0.10f * t));
            const Vec3 q = p + dir * step, up = normalize(cross(side, dir));
            if (s < segs - 1) b.cylinder(p, q, 0.020f * (1.1f - t), 0.020f * (1.0f - t), 3, mat);
            const float leafLen = (0.62f * std::sin(std::min(1.0f, t * 1.5f + 0.18f) * kPi * 0.5f) * (1.15f - 0.75f * t));
            for (int j = 0; j < 3; ++j) {
                const Vec3 r0 = p + (q - p) * ((float(j) + dice(0.1f, 0.9f)) / 3);
                for (int m = -1; m <= 1; m += 2) {
                    const Vec3 out = normalize(side * float(m) + dir * 0.75f + up * (0.32f + twist * float(m)));
                    const Vec3 tip = r0 + out * leafLen * dice(0.85f, 1.1f) - Y * (0.30f * leafLen), mid = r0 + out * (0.5f * leafLen) - Y * (0.05f * leafLen);
                    const Vec3 wide = normalize(cross(out, up)) * 0.024f;
                    const float uv[6] = {0, 0, 1, 0, 1, 1};
                    b.triangle(r0 - wide * 0.6f, r0 + wide * 0.6f, mid + wide, mat, uv);
                    b.triangle(r0 - wide * 0.6f, mid + wide, mid - wide, mat, uv);
                    b.triangle(mid - wide, mid + wide, tip, mat, uv);
                }
            }
            p = q;
        }
    }
}

void leafCloud(MeshBuilder& b, Dice& dice, const Vec3& c, const Vec3& r, int count, float size, int mat, float petals, bool boxy) {
    for (int k = 0; k < count; ++k) {
        const float z = dice(-1, 1), a = dice(0, 2 * kPi), s = std::sqrt(1 - z * z);
        Vec3 d(s * std::cos(a), z, s * std::sin(a));
        if (boxy) { // en la cara de una caja, para los setos recortados
            const float m = std::max({std::fabs(d.x), std::fabs(d.y), std::fabs(d.z)});
            d = d / m;
        }
        const float in = 1 - 0.30f * dice() * dice();
        const Vec3 p = c + Vec3(d.x * r.x, d.y * r.y, d.z * r.z) * in;
        const Vec3 n = normalize(d + Vec3(dice(-1, 1), dice(-0.4f, 1), dice(-1, 1)) * 0.9f), t = normalize(cross(n, Vec3(dice(-1, 1), dice(-1, 1), dice(-1, 1)) + Vec3(0.01f, 0.02f, 0)));
        const Vec3 w = cross(n, t) * (size * 0.33f);
        const float l = size * dice(0.7f, 1.25f), uv[6] = {0, 0, 1, 0, 1, 1};
        const int m = dice.chance(petals) ? int(mPetal) : mat;
        b.triangle(p, p + t * (0.45f * l) + w, p + t * l, m, uv);
        b.triangle(p, p + t * l, p + t * (0.45f * l) - w, m, uv);
    }
}

void shadeTree(MeshBuilder& b, int seed) {
    Dice dice{0xC8000u + uint32_t(seed) * 1039u};
    const float H = dice(3.0f, 4.2f);
    b.cylinder(Vec3(0, 0, 0), Vec3(0.1f, H, 0.05f), 0.17f, 0.11f, 9, mBark);
    const int limbs = 7;
    for (int k = 0; k < limbs; ++k) {
        const float a = 2.4f * float(k), reach = dice(1.2f, 2.4f);
        const Vec3 from(0.08f, H * dice(0.7f, 1.0f), 0.04f), to = from + Vec3(std::cos(a) * reach, dice(1.0f, 2.4f), std::sin(a) * reach);
        b.cylinder(from, to, 0.065f, 0.025f, 5, mBark);
        leafCloud(b, dice, to, Vec3(dice(1.0f, 1.5f), dice(0.7f, 1.1f), dice(1.0f, 1.5f)), 1500, 0.19f, mLeaf, 0, false);
    }
}

// ---------------------------------------------------------------- coches

// Carrocería: secciones a lo largo del coche (z hacia delante), cada una un perfil de medio ancho, y su simétrica.
void car(MeshBuilder& b, int style) {
    Dice dice{0xD9000u + uint32_t(style) * 1049u};
    // style: 0 berlina, 1 SUV, 2 compacto, 3 deportivo, 4 furgoneta ligera, 5 taxi
    const int kind = style % 6;
    const float len = (const float[]){4.75f, 4.80f, 4.05f, 4.45f, 5.40f, 4.85f}[kind], wid = (const float[]){0.91f, 0.96f, 0.88f, 0.95f, 0.98f, 0.92f}[kind];
    const float roofY = (const float[]){1.44f, 1.74f, 1.50f, 1.24f, 1.80f, 1.50f}[kind], belt = (const float[]){0.92f, 1.10f, 0.95f, 0.80f, 1.12f, 0.95f}[kind];
    const float hood = (const float[]){0.80f, 1.00f, 0.86f, 0.68f, 1.05f, 0.84f}[kind], tail = (const float[]){0.92f, 1.10f, 0.98f, 0.84f, 1.10f, 0.95f}[kind];
    // Dónde empieza y acaba el habitáculo (fracción desde atrás): luneta, techo, parabrisas.
    const float g0 = (const float[]){0.13f, 0.03f, 0.04f, 0.10f, 0.42f, 0.13f}[kind], g1 = (const float[]){0.30f, 0.13f, 0.17f, 0.34f, 0.46f, 0.30f}[kind];
    const float g2 = (const float[]){0.55f, 0.58f, 0.56f, 0.50f, 0.64f, 0.56f}[kind], g3 = (const float[]){0.72f, 0.74f, 0.75f, 0.72f, 0.77f, 0.73f}[kind];
    const float bottom = kind == 1 || kind == 4 ? 0.30f : 0.20f, wheelR = kind == 1 || kind == 4 ? 0.37f : 0.33f;
    const float zr = -0.5f * len + 0.18f * len, zf = 0.5f * len - 0.175f * len;
    const auto smooth = [](float a, float c, float v) { const float t = std::clamp((v - a) / (c - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    const auto shoulder = [&](float t) { // altura del capó, la cintura y el maletero
        const float nose = smooth(1.0f, 0.93f, t), rear = smooth(0.0f, 0.04f, t);
        const float y = t > g3 ? hood + (belt - hood) * smooth(1.0f, g3, t) * 0.8f : t < g0 ? tail : belt;
        return (y - 0.16f * (1 - nose) - 0.06f * (1 - rear));
    };
    const auto halfWidth = [&](float t) { return wid * (1 - 0.16f * std::pow(std::fabs(t - 0.48f) / 0.52f, 4.0f) - 0.10f * smooth(0.965f, 1.0f, t) - 0.06f * smooth(0.03f, 0.0f, t)); };
    const auto roof = [&](float t) { // altura del techo: 0 si no hay habitáculo
        if (t <= g0 || t >= g3) return 0.0f;
        const float up = std::min(smooth(g0, g1, t), smooth(g3, g2, t));
        return up * (roofY - belt) * (1 - 0.05f * std::fabs(t - 0.45f));
    };
    const int N = 72, M = 9;
    std::vector<Vec3> grid(size_t(N + 1) * (M + 1));
    const auto at = [&](int i, int j) -> Vec3& { return grid[size_t(i) * (M + 1) + size_t(j)]; };
    for (int i = 0; i <= N; ++i) {
        const float t = float(i) / N, z = (t - 0.5f) * len, w = halfWidth(t), s = shoulder(t);
        const float lowY = bottom + 0.10f * (smooth(0.05f, 0.0f, t) + smooth(0.94f, 1.0f, t));
        // Pasos de rueda.
        float arch = 0;
        for (float zc : {zr, zf}) {
            const float q = (z - zc) / (wheelR + 0.075f);
            if (std::fabs(q) < 1) arch = std::max(arch, wheelR + (wheelR + 0.075f) * std::sqrt(1 - q * q));
        }
        const float under = std::max(lowY, arch);
        const float prof[M + 1][2] = {{0.93f, 0}, {0.985f, 0.10f}, {1.0f, 0.32f}, {1.0f, 0.55f}, {0.985f, 0.78f}, {0.95f, 0.93f}, {0.86f, 1.0f}, {0.60f, 1.028f}, {0.30f, 1.042f}, {0, 1.046f}};
        for (int j = 0; j <= M; ++j) at(i, j) = Vec3(w * prof[j][0], std::min(under + (s - under) * std::min(prof[j][1], 1.0f), s) + s * (std::max(prof[j][1], 1.0f) - 1.0f), z);
    }
    const auto lattice = [&](const std::vector<Vec3>& g, int n, int m, const std::function<int(int, int)>& mat) {
        const auto G = [&](int i, int j) { return g[size_t(std::clamp(i, 0, n)) * size_t(m + 1) + size_t(std::clamp(j, 0, m))]; };
        const auto normal = [&](int i, int j) {
            Vec3 q = cross(G(i + 1, j) - G(i - 1, j), G(i, j + 1) - G(i, j - 1));
            return length(q) > 1e-9f ? normalize(q) : Y;
        };
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < m; ++j) {
                const int k = mat(i, j);
                if (k < 0) continue;
                for (int side = 0; side < 2; ++side) {
                    const float f = side ? -1.0f : 1.0f;
                    const auto P = [&](int a, int c) { Vec3 v = G(a, c); v.x *= f; return v; };
                    const auto Q = [&](int a, int c) { Vec3 v = normal(a, c); v.x *= f; return v; };
                    const float uv[6] = {0, 0, 1, 0, 1, 1};
                    if (side == 0) {
                        const Vec3 p0[3] = {P(i, j), P(i + 1, j), P(i + 1, j + 1)}, n0[3] = {Q(i, j), Q(i + 1, j), Q(i + 1, j + 1)}, p1[3] = {P(i, j), P(i + 1, j + 1), P(i, j + 1)}, n1[3] = {Q(i, j), Q(i + 1, j + 1), Q(i, j + 1)};
                        b.triangleSmooth(p0, n0, uv, k);
                        b.triangleSmooth(p1, n1, uv, k);
                    } else {
                        const Vec3 p0[3] = {P(i, j), P(i + 1, j + 1), P(i + 1, j)}, n0[3] = {Q(i, j), Q(i + 1, j + 1), Q(i + 1, j)}, p1[3] = {P(i, j), P(i, j + 1), P(i + 1, j + 1)}, n1[3] = {Q(i, j), Q(i, j + 1), Q(i + 1, j + 1)};
                        b.triangleSmooth(p0, n0, uv, k);
                        b.triangleSmooth(p1, n1, uv, k);
                    }
                }
            }
    };
    // El morro y la trasera se cierran con una curva suave, no con una tapa plana.
    {
        const float cap[4][2] = {{0.985f, 0.022f}, {0.93f, 0.050f}, {0.78f, 0.068f}, {0.0f, 0.076f}};
        std::vector<Vec3> all;
        const auto ring = [&](int i, float k, float push) {
            const float mid = 0.5f * (at(i, 0).y + at(i, M).y);
            for (int j = 0; j <= M; ++j) { const Vec3 p = at(i, j); all.push_back(Vec3(p.x * k, mid + (p.y - mid) * k, p.z + push)); }
        };
        for (int c = 3; c >= 0; --c) ring(0, cap[c][0], -cap[c][1]);
        for (int i = 0; i <= N; ++i) ring(i, 1, 0);
        for (int c = 0; c < 4; ++c) ring(N, cap[c][0], cap[c][1]);
        grid.swap(all);
    }
    lattice(grid, N + 8, M, [&](int i, int j) { return j == 0 && i > 3 && i < N + 4 ? int(mPlastic) : int(mCarPaint); });
    // Habitáculo.
    const int NC = 44, MC = 7;
    std::vector<Vec3> cabin(size_t(NC + 1) * (MC + 1));
    for (int i = 0; i <= NC; ++i) {
        const float t = g0 + (g3 - g0) * float(i) / NC, z = (t - 0.5f) * len, w = halfWidth(t), s = shoulder(t) * 0.985f, h = roof(t);
        const float prof[MC + 1][2] = {{0.93f, 0}, {0.89f, 0.30f}, {0.835f, 0.62f}, {0.79f, 0.86f}, {0.72f, 0.965f}, {0.56f, 1.0f}, {0.28f, 1.018f}, {0, 1.024f}};
        for (int j = 0; j <= MC; ++j) cabin[size_t(i) * (MC + 1) + size_t(j)] = Vec3(w * prof[j][0], s + h * prof[j][1], z);
    }
    const float pillarB = (0.5f * (g1 + g2) - g0) / (g3 - g0), ra = (g1 - g0) / (g3 - g0), rb = (g2 - g0) / (g3 - g0);
    lattice(cabin, NC, MC, [&](int i, int j) {
        const float t = (float(i) + 0.5f) / NC;
        const bool screen = t < ra * 0.88f || t > rb + (1 - rb) * 0.14f;
        if (j >= 3) return screen && j >= 4 ? int(mCarGlass) : int(mCarPaint);                      // parabrisas y luneta, o techo
        if (std::fabs(t - pillarB) < 0.016f) return int(mPlastic);
        if (t < ra * 0.55f || t > rb + (1 - rb) * 0.72f) return int(mCarPaint);                     // montantes
        return int(mCarGlass);
    });
    // Bajos, para que no se vea a través.
    b.box(Vec3(-wid * 0.86f, bottom - 0.02f, -0.47f * len), Vec3(wid * 0.86f, bottom + 0.16f, 0.47f * len), mCarDark);
    b.box(Vec3(-wid * 0.80f, bottom + 0.1f, -0.44f * len), Vec3(wid * 0.80f, belt * 0.8f, 0.42f * len), mCarDark, 1, 63 & ~8);
    // Ruedas.
    for (float z : {zr, zf})
        for (float m : {-1.0f, 1.0f}) {
            const float xo = m * (wid * 0.985f), xi = m * (wid - 0.23f);
            b.cylinder(Vec3(xi, wheelR, z), Vec3(xo - m * 0.02f, wheelR, z), wheelR, wheelR, 26, mTyre);
            b.cylinder(Vec3(xo - m * 0.02f, wheelR, z), Vec3(xo, wheelR, z), wheelR, wheelR * 0.93f, 26, mTyre);
            b.cylinder(Vec3(xo, wheelR, z), Vec3(xo + m * 0.001f, wheelR, z), wheelR * 0.93f, wheelR * 0.70f, 26, mTyre);
            b.cylinder(Vec3(xo - m * 0.05f, wheelR, z), Vec3(xo - m * 0.049f, wheelR, z), wheelR * 0.70f, 0.001f, 26, mCarDark);
            const int spokes = 5 + dice.pick(3);
            for (int k = 0; k < spokes; ++k) {
                const float a = 2 * kPi * float(k) / float(spokes);
                const Vec3 u(0, std::cos(a), std::sin(a)), v(0, -std::sin(a), std::cos(a)), c(xo - m * 0.012f, wheelR, z);
                const float r0 = 0.05f, r1 = wheelR * 0.69f;
                const Vec3 p0 = c + u * r0 - v * 0.035f, p1 = c + u * r1 - v * 0.028f, p2 = c + u * r1 + v * 0.028f, p3 = c + u * r0 + v * 0.035f;
                if (m > 0) b.quad(p0, p1, p2, p3, mRim, 0, 0, 1, 1);
                else b.quad(p3, p2, p1, p0, mRim, 0, 0, 1, 1);
            }
            b.cylinder(Vec3(xo - m * 0.02f, wheelR, z), Vec3(xo - m * 0.004f, wheelR, z), 0.06f, 0.05f, 14, mRim, true);
            b.cylinder(Vec3(xo - m * 0.03f, wheelR, z), Vec3(xo - m * 0.006f, wheelR, z), wheelR * 0.71f, wheelR * 0.69f, 26, mRim);
        }
    // Calandra, ópticas, tomas de aire, matrículas, juntas de las puertas, tiradores y retrovisores.
    const float zF = 0.5f * len + 0.074f, zB = -0.5f * len - 0.074f, noseY = shoulder(1.0f), rearY = shoulder(0.0f);
    const auto section = [&](float t, int j) { return grid[size_t(std::clamp(int(t * N + 0.5f), 0, N) + 4) * (M + 1) + size_t(j)]; };
    b.box(Vec3(-0.40f, noseY - 0.175f, zF - 0.10f), Vec3(0.40f, noseY - 0.070f, zF + 0.004f), mPlastic);
    for (int k = 0; k < 3; ++k) b.box(Vec3(-0.39f, noseY - 0.160f + 0.034f * float(k), zF), Vec3(0.39f, noseY - 0.151f + 0.034f * float(k), zF + 0.009f), mRim);
    b.box(Vec3(-0.62f, bottom + 0.12f, zF - 0.12f), Vec3(0.62f, noseY - 0.25f, zF - 0.002f), mPlastic);
    b.box(Vec3(-0.17f, noseY - 0.235f, zF - 0.02f), Vec3(0.17f, noseY - 0.185f, zF + 0.010f), mPlate);
    b.box(Vec3(-0.70f, bottom + 0.10f, zB - 0.001f), Vec3(0.70f, bottom + 0.24f, zB + 0.10f), mPlastic);
    b.box(Vec3(-0.17f, rearY - 0.30f, zB - 0.010f), Vec3(0.17f, rearY - 0.19f, zB + 0.05f), mPlate);
    for (float m : {-1.0f, 1.0f}) {
        const float z = (g3 - 0.075f - 0.5f) * len, x = m * (halfWidth(g3) * 0.95f);
        b.box(Vec3(std::min(x, x + m * 0.20f), belt + 0.02f, z), Vec3(std::max(x, x + m * 0.20f), belt + 0.15f, z + 0.11f), mCarPaint);
        const float in = 0.46f, outX = wid * 0.83f; // (encendidas van aparte, ver HeadLight)
        b.box(Vec3(m > 0 ? in : -outX, noseY - 0.165f, zF - 0.16f), Vec3(m > 0 ? outX : -in, noseY - 0.065f, zF - 0.006f), mOptic);
        b.box(Vec3(m > 0 ? in - 0.01f : -outX - 0.01f, noseY - 0.178f, zF - 0.17f), Vec3(m > 0 ? outX + 0.01f : -in + 0.01f, noseY - 0.165f, zF - 0.003f), mCarDark);
        b.box(Vec3(m > 0 ? in : -outX, rearY - 0.20f, zB + 0.004f), Vec3(m > 0 ? outX : -in, rearY - 0.075f, zB + 0.16f), mRearOptic);
        const float joints[3] = {g3 - 0.055f, 0.5f * (g1 + g2) + 0.005f, std::max(g0 + 0.02f, 0.235f)};
        for (int q = 0; q < (kind == 3 || kind == 4 ? 2 : 3); ++q) {
            std::vector<Vec3> line;
            for (int j = 1; j <= 5; ++j) { Vec3 p = section(joints[q], j); p.x = m * (p.x - 0.0015f); line.push_back(p); }
            b.tube(line, 0.0042f, 4, mCarDark);
            if (q == 2) continue;
            const Vec3 h = section(joints[q + 1 < 3 ? q + 1 : q] + 0.035f, 4);
            b.box(Vec3(m > 0 ? h.x - 0.01f : -h.x - 0.022f, h.y - 0.02f, h.z), Vec3(m > 0 ? h.x + 0.022f : -h.x + 0.01f, h.y + 0.012f, h.z + 0.19f), mCarPaint);
        }
    }
    if (kind == 5) { // el piloto del taxi
        b.box(Vec3(-0.26f, roofY + 0.02f, -0.18f), Vec3(0.26f, roofY + 0.17f, 0.0f), mLamp);
    }
}

} // namespace

// ---------------------------------------------------------------- el catálogo

bool buildCityMoulds(const std::string& folder, const std::string& carFile, CityCatalog& cat, CityMeshes& out, std::atomic<int>& done, std::string& error) {
    const std::vector<Mesh::Material> common = commonMaterials(folder);
    if (common[mGroundRoad].textureData.empty()) {
        error = "Faltan las piezas de la ciudad en " + folder + " (ver el README)";
        return false;
    }
    { // un triángulo por material, para que viajen a la tarjeta
        MeshBuilder b;
        for (int i = 0; i < mCount; ++i) b.quad(Vec3(float(i), -900, 0), Vec3(float(i) + 0.5f, -900, 0), Vec3(float(i) + 0.5f, -899.5f, 0), Vec3(float(i), -899.5f, 0), i, 0, 0, 1, 1);
        out.materials = b.finish(common);
    }
    const auto add = [&](CityKind kind, const std::string& name, Mesh mesh, const Vec3& lo, const Vec3& hi, bool own) -> CityMould& {
        CityMould m;
        m.kind = kind;
        m.name = name;
        m.lo = lo;
        m.hi = hi;
        cat.byKind[size_t(kind)].push_back(int(cat.moulds.size()));
        cat.moulds.push_back(m);
        out.meshes.push_back(std::move(mesh));
        out.own.push_back(own);
        ++done;
        return cat.moulds.back();
    };
    const auto code = [&](CityKind kind, const std::string& name, const std::function<void(MeshBuilder&)>& f) -> CityMould& {
        MeshBuilder b;
        f(b);
        const Vec3 lo = b.lo, hi = b.hi;
        return add(kind, name, b.finish(), lo, hi, false);
    };
    const auto building = [&](CityKind kind, const std::string& name, Built r) {
        const Vec3 lo = r.b.lo, hi = r.b.hi;
        CityMould& m = add(kind, name, r.b.finish(), Vec3(-0.5f * r.w, lo.y, std::min(-r.d, lo.z)), Vec3(0.5f * r.w, hi.y, 0), false);
        m.floors = r.floors;
        m.hooks = r.hooks;
        m.lamps = r.lamps;
        m.lampColor = r.lampColor * 5.0f; // lo que llega a un metro
        m.lampRadius = 0.12f;
    };
    // Los moldes de edificio son independientes: cada uno en un hilo.
    struct Job { CityKind kind; std::string name; std::function<Built()> make; Built r; };
    std::vector<Job> jobs;
    for (int i = 0; i < 18; ++i) jobs.push_back({CityKind::Deco, "hotel " + std::to_string(i), [i] { return decoHotel(i); }, {}});
    for (int i = 0; i < 16; ++i) jobs.push_back({CityKind::Apartment, "pisos " + std::to_string(i), [i] { return apartments(i); }, {}});
    for (int i = 0; i < 10; ++i) jobs.push_back({CityKind::Tower, "torre " + std::to_string(i), [i] { return condoTower(i); }, {}});
    for (int i = 0; i < 12; ++i) jobs.push_back({CityKind::Office, "rascacielos " + std::to_string(i), [i] { return officeTower(i); }, {}});
    for (int i = 0; i < 20; ++i) jobs.push_back({CityKind::Shop, "local " + std::to_string(i), [i] { return shop(i); }, {}});
    for (int i = 0; i < 10; ++i) jobs.push_back({CityKind::House, "casa " + std::to_string(i), [i] { return house(i); }, {}});
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < int(jobs.size()); ++i) jobs[size_t(i)].r = jobs[size_t(i)].make();
    for (Job& j : jobs) building(j.kind, j.name, std::move(j.r));

    // Las plantas: las de verdad si están (tools/verde_prepara.py); si no, las hechas aquí.
    const struct { CityKind kind; const char* name; int often; } plants[] = {
        {CityKind::Palm, "palmera_coco", 2}, {CityKind::Palm, "palmera_datil", 3}, {CityKind::Palm, "palmera_real1", 3}, {CityKind::Palm, "palmera_real2", 3}, {CityKind::Palm, "palmera_abanico", 1},
        {CityKind::Tree, "arbol_isla", 1}, {CityKind::Tree, "arbol_copa", 1}, {CityKind::Bush, "arbusto_a", 2}, {CityKind::Bush, "arbusto_b", 2}, {CityKind::Bush, "arbusto_c", 1}, {CityKind::Bush, "arbusto_d", 2},
        {CityKind::Bush, "helechos", 2}, {CityKind::Flowers, "flores_a", 1}, {CityKind::Flowers, "flores_b", 1}, {CityKind::Flowers, "flores_c", 1}, {CityKind::Hedge, "arbusto_c", 1}};
    const bool planted = bool(std::ifstream(folder + "/verde/palmera_real1.glb"));
    if (planted) {
        std::vector<Mesh> grown(std::size(plants));
#pragma omp parallel for schedule(dynamic)
        for (int i = 0; i < int(std::size(plants)); ++i) {
            std::string e;
            grown[size_t(i)].gpuOnly = grown[size_t(i)].allPbr = true;
            grown[size_t(i)].load(folder + "/verde/" + plants[i].name + ".glb", e);
        }
        for (size_t i = 0; i < grown.size(); ++i) {
            if (!grown[i].triangleCount()) continue;
            std::vector<Mesh::Material> mats = grown[i].materials();
            for (Mesh::Material& m : mats) m.leaf = m.name.rfind("hoja", 0) == 0;
            MeshBuilder b;
            b.append(grown[i], [](const std::string&) { return true; }, Vec3(0, 0, 0), 0, 1, 0);
            grown[i] = Mesh(); // ya está copiada: que no ocupe dos veces
            const Vec3 lo = b.lo, hi = b.hi;
            add(plants[i].kind, plants[i].name, b.finish(std::move(mats)), lo, hi, true);
            auto& list = cat.byKind[size_t(plants[i].kind)];
            const int id = list.back();
            for (int k = 1; k < plants[i].often; ++k) list.push_back(id);
        }
    } else {
        for (int i = 0; i < 8; ++i) code(CityKind::Palm, "palmera " + std::to_string(i), [i](MeshBuilder& b) { palm(b, i); });
        for (int i = 0; i < 4; ++i) code(CityKind::Tree, "arbol " + std::to_string(i), [i](MeshBuilder& b) { shadeTree(b, i); });
        for (int i = 0; i < 4; ++i) code(CityKind::Bush, "arbusto " + std::to_string(i), [i](MeshBuilder& b) { Dice d{0xE1000u + uint32_t(i) * 31u}; leafCloud(b, d, Vec3(0, 0.42f, 0), Vec3(0.55f, 0.45f, 0.55f), 1900, 0.13f, mLeaf, 0, false); });
        for (int i = 0; i < 3; ++i) code(CityKind::Flowers, "buganvilla " + std::to_string(i), [i](MeshBuilder& b) { Dice d{0xE2000u + uint32_t(i) * 31u}; leafCloud(b, d, Vec3(0, 0.5f, 0), Vec3(0.75f, 0.55f, 0.6f), 2600, 0.11f, mLeaf, 0.45f, false); });
        for (int i = 0; i < 3; ++i) code(CityKind::Hedge, "seto " + std::to_string(i), [i](MeshBuilder& b) { Dice d{0xE3000u + uint32_t(i) * 31u}; leafCloud(b, d, Vec3(0, 0.42f, 0), Vec3(1.0f, 0.42f, 0.30f), 3600, 0.085f, mHedge, 0, true); });
    }

    // Farolas modernas de brazo, las de la avenida.
    for (int i = 0; i < 2; ++i) {
        CityMould& m = code(CityKind::Lamp, "farola de brazo", [i](MeshBuilder& b) {
            const float h = i ? 8.2f : 9.2f, reach = 2.1f;
            b.cylinder(Vec3(0, 0, 0), Vec3(0, 0.5f, 0), 0.13f, 0.12f, 12, mPole);
            b.cylinder(Vec3(0, 0.5f, 0), Vec3(0, h - 0.5f, 0), 0.085f, 0.055f, 12, mPole);
            std::vector<Vec3> arm;
            for (int k = 0; k <= 8; ++k) { const float a = 0.5f * kPi * float(k) / 8; arm.push_back(Vec3(0, h - 0.5f + 0.5f * std::sin(a), reach * (1 - std::cos(a)))); }
            b.tube(arm, 0.042f, 8, mPole);
            b.box(Vec3(-0.13f, h - 0.045f, reach - 0.15f), Vec3(0.13f, h + 0.05f, reach + 0.52f), mPole);
            b.quad(Vec3(-0.10f, h - 0.05f, reach - 0.10f), Vec3(0.10f, h - 0.05f, reach - 0.10f), Vec3(0.10f, h - 0.05f, reach + 0.47f), Vec3(-0.10f, h - 0.05f, reach + 0.47f), mLamp, 0, 0, 1, 1);
        });
        m.lamps = {Vec3(0, (i ? 8.2f : 9.2f) - 0.16f, 2.28f)};
        m.lampColor = Vec3(1.0f, 0.66f, 0.36f) * 26.0f;
        m.lampRadius = 0.16f;
    }
    // Semáforo: báculo con brazo sobre la calzada (hacia -x) y su caja.
    code(CityKind::Signal, "semaforo", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 5.9f, 0), 0.11f, 0.08f, 12, mPole);
        b.cylinder(Vec3(0, 5.7f, 0), Vec3(-6.2f, 6.1f, 0), 0.07f, 0.045f, 10, mPole);
        for (float x : {-3.4f, -5.8f}) {
            const float y = 5.55f;
            b.box(Vec3(x - 0.17f, y - 0.52f, -0.13f), Vec3(x + 0.17f, y + 0.52f, 0.13f), mPaintYellow, 1);
            b.box(Vec3(x - 0.27f, y - 0.62f, -0.03f), Vec3(x + 0.27f, y + 0.62f, 0.0f), mDark, 1);
            for (int k = -1; k <= 1; ++k) b.cylinder(Vec3(x, y + 0.33f * float(k), 0.13f), Vec3(x, y + 0.33f * float(k), 0.31f), 0.125f, 0.125f, 14, mDark);
        }
        b.box(Vec3(-0.16f, 2.3f, 0.09f), Vec3(0.16f, 2.75f, 0.28f), mDark);
        b.box(Vec3(-0.9f, 6.35f, -0.02f), Vec3(-2.7f, 6.35f, 0.02f), mDark);
    });
    code(CityKind::StreetSign, "rotulo de calle", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 3.0f, 0), 0.035f, 0.035f, 8, mPole);
        b.box(Vec3(-0.5f, 2.72f, -0.012f), Vec3(0.5f, 2.95f, 0.012f), mDark);
        b.box(Vec3(-0.012f, 2.45f, -0.5f), Vec3(0.012f, 2.68f, 0.5f), mDark);
    });
    code(CityKind::SignalLight, "luz de semaforo", [](MeshBuilder& b) { b.cylinder(Vec3(0, 0, 0), Vec3(0, 0, 0.01f), 0.105f, 0.105f, 16, mSignal, true); });
    code(CityKind::HeadLight, "faro", [](MeshBuilder& b) { b.cylinder(Vec3(-0.05f, 0, 0), Vec3(-0.05f, 0, 0.004f), 0.042f, 0.042f, 16, mSignal, true); b.cylinder(Vec3(0.06f, 0, 0), Vec3(0.06f, 0, 0.004f), 0.030f, 0.030f, 16, mSignal, true); });
    code(CityKind::TailLight, "piloto", [](MeshBuilder& b) { b.cylinder(Vec3(-0.075f, 0, -0.004f), Vec3(-0.075f, 0, 0), 0.036f, 0.036f, 14, mSignal, true); b.cylinder(Vec3(0.045f, 0, -0.004f), Vec3(0.045f, 0, 0), 0.030f, 0.030f, 14, mSignal, true); });

    // El detalle de la acera.
    code(CityKind::Meter, "parquimetro", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 1.12f, 0), 0.032f, 0.032f, 10, mPole);
        b.box(Vec3(-0.085f, 1.12f, -0.055f), Vec3(0.085f, 1.36f, 0.055f), mDark);
        b.cylinder(Vec3(0, 1.36f, -0.055f), Vec3(0, 1.36f, 0.055f), 0.085f, 0.085f, 16, mDark, true);
        b.box(Vec3(-0.055f, 1.30f, 0.055f), Vec3(0.055f, 1.40f, 0.060f), mCarGlass);
        b.box(Vec3(-0.03f, 1.18f, 0.055f), Vec3(0.03f, 1.24f, 0.066f), mRim);
    });
    code(CityKind::NewsBox, "expendedor de prensa", [](MeshBuilder& b) {
        b.box(Vec3(-0.24f, 0.32f, -0.20f), Vec3(0.24f, 1.02f, 0.20f), mNewsBox);
        b.box(Vec3(-0.19f, 0.58f, 0.20f), Vec3(0.19f, 0.96f, 0.206f), mCarGlass);
        b.box(Vec3(-0.17f, 0.47f, 0.20f), Vec3(0.17f, 0.52f, 0.235f), mRim);
        b.box(Vec3(-0.20f, 1.02f, -0.12f), Vec3(0.02f, 1.16f, 0.02f), mNewsBox);
        for (float x : {-0.20f, 0.17f}) for (float z : {-0.17f, 0.14f}) b.box(Vec3(x, 0, z), Vec3(x + 0.03f, 0.32f, z + 0.03f), mDark);
    });
    code(CityKind::MailBox, "buzon", [](MeshBuilder& b) {
        b.box(Vec3(-0.26f, 0.22f, -0.24f), Vec3(0.26f, 0.98f, 0.24f), mMailBox);
        b.cylinder(Vec3(-0.26f, 0.98f, 0), Vec3(0.26f, 0.98f, 0), 0.24f, 0.24f, 24, mMailBox, true);
        b.box(Vec3(-0.19f, 0.99f, 0.20f), Vec3(0.19f, 1.07f, 0.262f), mRim);
        for (float x : {-0.23f, 0.18f}) for (float z : {-0.21f, 0.16f}) b.box(Vec3(x, 0, z), Vec3(x + 0.05f, 0.22f, z + 0.05f), mMailBox);
    });
    code(CityKind::BikeRack, "aparcabicis", [](MeshBuilder& b) {
        for (int k = 0; k < 3; ++k) {
            std::vector<Vec3> p{Vec3(0.8f * float(k - 1), 0, -0.38f)};
            for (int q = 0; q <= 10; ++q) { const float a = kPi * float(q) / 10; p.push_back(Vec3(0.8f * float(k - 1), 0.62f + 0.24f * std::sin(a), -0.38f * std::cos(a))); }
            p.push_back(Vec3(0.8f * float(k - 1), 0, 0.38f));
            b.tube(p, 0.024f, 8, mRim);
        }
    });
    for (int i = 0; i < 4; ++i) code(CityKind::SignPost, "senal " + std::to_string(i), [i](MeshBuilder& b) mutable {
        const float h = i == 0 ? 2.35f : 2.75f;
        b.box(Vec3(-0.025f, 0, -0.02f), Vec3(0.025f, h, 0.0f), mMetal);
        i = i == 1 ? 3 : i; // (el stop, sólo donde toca)
        const float w = i == 1 ? 0.30f : 0.16f, y0 = h - (i == 1 ? 0.62f : 0.48f);
        b.box(Vec3(-w, y0, 0.0f), Vec3(w, h - 0.02f, 0.004f), mMetal);
        b.quad(Vec3(-w, y0, 0.006f), Vec3(w, y0, 0.006f), Vec3(w, h - 0.02f, 0.006f), Vec3(-w, h - 0.02f, 0.006f), mSign, float(i), 0, float(i) + 0.999f, 1);
        if (i >= 2) b.quad(Vec3(-w, y0 - 0.36f, 0.006f), Vec3(w, y0 - 0.36f, 0.006f), Vec3(w, y0 - 0.04f, 0.006f), Vec3(-w, y0 - 0.04f, 0.006f), mSign, 4, 0, 4.999f, 1);
    });
    code(CityKind::ABoard, "caballete", [](MeshBuilder& b) {
        for (float m : {-1.0f, 1.0f}) {
            const Vec3 p0(-0.3f * m, 0.02f, 0.26f * m), p1(0.3f * m, 0.02f, 0.26f * m), p2(0.3f * m, 1.0f, 0.03f * m), p3(-0.3f * m, 1.0f, 0.03f * m);
            b.quad(p0, p1, p2, p3, mPoster, 0, 0, 1, 1);
            b.quad(p1, p0, p3, p2, mWood, 0, 0, 1, 1);
        }
    });
    code(CityKind::Cone, "cono", [](MeshBuilder& b) {
        b.box(Vec3(-0.19f, 0, -0.19f), Vec3(0.19f, 0.03f, 0.19f), mCone);
        const float r[5] = {0.135f, 0.098f, 0.072f, 0.045f, 0.028f}, y[5] = {0.03f, 0.27f, 0.42f, 0.60f, 0.71f};
        for (int k = 0; k < 4; ++k) b.cylinder(Vec3(0, y[k], 0), Vec3(0, y[k + 1], 0), r[k], r[k + 1], 18, k == 1 || k == 3 ? mPaper : mCone);
    });
    for (int i = 0; i < 3; ++i) code(CityKind::Planter, "jardinera " + std::to_string(i), [i, planted](MeshBuilder& b) {
        Dice d{0xE7000u + uint32_t(i) * 77u};
        if (i < 2) {
            b.cylinder(Vec3(0, 0, 0), Vec3(0, 0.62f, 0), 0.34f, 0.46f, 26, i ? mConcrete : mDark);
            b.cylinder(Vec3(0, 0.62f, 0), Vec3(0, 0.66f, 0), 0.48f, 0.48f, 26, i ? mConcrete : mDark, true);
            if (!planted) leafCloud(b, d, Vec3(0, 0.95f, 0), Vec3(0.42f, 0.42f, 0.42f), 1100, 0.12f, mLeaf, i ? 0.3f : 0.0f, false);
        } else {
            b.box(Vec3(-0.8f, 0, -0.28f), Vec3(0.8f, 0.55f, 0.28f), mWood);
            if (!planted) leafCloud(b, d, Vec3(0, 0.78f, 0), Vec3(0.78f, 0.34f, 0.27f), 1800, 0.10f, mLeaf, 0.2f, false);
        }
    });
    code(CityKind::PowerPole, "poste de la luz", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 10.6f, 0), 0.16f, 0.11f, 12, mWood);
        b.box(Vec3(-1.25f, 9.75f, -0.06f), Vec3(1.25f, 9.88f, 0.06f), mWood);
        b.box(Vec3(-0.95f, 8.75f, -0.05f), Vec3(0.95f, 8.86f, 0.05f), mWood);
        for (float x : {-1.1f, -0.45f, 0.45f, 1.1f}) b.cylinder(Vec3(x, 9.88f, 0), Vec3(x, 10.04f, 0), 0.045f, 0.03f, 8, mCarGlass);
        b.cylinder(Vec3(0.34f, 7.3f, 0), Vec3(0.34f, 8.35f, 0), 0.24f, 0.24f, 18, mMetal, true); // transformador
        b.box(Vec3(0.05f, 7.5f, -0.05f), Vec3(0.2f, 8.1f, 0.05f), mDark);
        b.tube({Vec3(-0.17f, 0, 0), Vec3(-0.15f, 6.8f, 0)}, 0.03f, 6, mPole);
        b.box(Vec3(-0.12f, 1.75f, 0.14f), Vec3(0.12f, 2.05f, 0.17f), mPaper);
    });
    code(CityKind::Wire, "cables", [](MeshBuilder& b) { // un vano de un metro de largo, que se estira
        for (const Vec3& w : {Vec3(-1.1f, 10.04f, 0.35f), Vec3(-0.45f, 10.04f, 0.35f), Vec3(0.45f, 10.04f, 0.4f), Vec3(1.1f, 10.04f, 0.35f), Vec3(-0.8f, 8.8f, 0.55f), Vec3(0.7f, 8.8f, 0.6f), Vec3(0.1f, 7.1f, 0.75f)}) {
            std::vector<Vec3> p;
            for (int k = 0; k <= 14; ++k) { const float t = float(k) / 14; p.push_back(Vec3(w.x, w.y - 4 * w.z * t * (1 - t), t)); }
            for (size_t k = 0; k + 1 < p.size(); ++k) b.cylinder(p[k], p[k + 1], w.y < 9 ? 0.018f : 0.009f, w.y < 9 ? 0.018f : 0.009f, 3, mPlastic);
        }
    });
    for (int i = 0; i < 3; ++i) code(CityKind::Litter, "hojas y papeles " + std::to_string(i), [i](MeshBuilder& b) {
        Dice d{0xE8000u + uint32_t(i) * 131u};
        for (int k = 0; k < 130; ++k) {
            const float a = d(0, 2 * kPi), r = 1.9f * std::sqrt(d()), s = k < 3 ? d(0.035f, 0.065f) : d(0.012f, 0.028f), t = d(0, 2 * kPi);
            const Vec3 c(r * std::cos(a), d(0.004f, 0.012f), 0.35f * r * std::sin(a)), u(std::cos(t) * s, d(0, 0.35f) * s, std::sin(t) * s), v(-std::sin(t) * s * 0.55f, d(0, 0.3f) * s, std::cos(t) * s * 0.55f);
            b.quad(c - u - v, c + u - v, c + u + v, c - u + v, k < 3 ? mPaper : mLeafLitter, 0, 0, 1, 1);
        }
    });
    code(CityKind::Drain, "sumidero", [](MeshBuilder& b) {
        b.box(Vec3(-0.45f, -0.02f, -0.30f), Vec3(0.45f, 0.008f, 0.30f), mDark);
        for (int k = 0; k < 12; ++k) b.box(Vec3(-0.40f + 0.068f * float(k), 0.008f, -0.25f), Vec3(-0.365f + 0.068f * float(k), 0.018f, 0.25f), mPole);
    });
    for (int i = 0; i < 2; ++i) code(CityKind::Arrow, i ? "flecha de giro" : "flecha", [i](MeshBuilder& b) {
        const float y = 0.004f, uv[6] = {0, 0, 1, 0, 0.5f, 1};
        if (!i) {
            b.panel(Vec3(-0.07f, y, 1.2f), X, -Z, 0.14f, 1.5f, mPaintWhite);
            b.triangle(Vec3(-0.30f, y, -0.3f), Vec3(0.30f, y, -0.3f), Vec3(0, y, -1.2f), mPaintWhite, uv);
        } else {
            b.panel(Vec3(-0.07f, y, 1.2f), X, -Z, 0.14f, 1.6f, mPaintWhite);
            b.panel(Vec3(0.07f, y, -0.26f), X, -Z, 0.40f, 0.14f, mPaintWhite);
            b.triangle(Vec3(0.47f, y, -0.02f), Vec3(1.15f, y, -0.33f), Vec3(0.47f, y, -0.64f), mPaintWhite, uv);
        }
    });

    // Del reparto americano: eje amarillo, captafaros, stop y el buzón de poste.
    code(CityKind::YellowLine, "linea amarilla", [](MeshBuilder& b) { b.panel(Vec3(-0.055f, 0.004f, 1.5f), X, -Z, 0.11f, 3.0f, mPaintYellow); });
    for (int i = 0; i < 2; ++i) code(CityKind::Stud, i ? "captafaro blanco" : "captafaro amarillo", [i](MeshBuilder& b) {
        const Vec3 a(-0.055f, 0.002f, 0.055f), c(0.055f, 0.002f, 0.055f), d(0.055f, 0.002f, -0.055f), e(-0.055f, 0.002f, -0.055f), up(0, 0.020f, 0);
        const auto in = [&](const Vec3& p) { return Vec3(p.x * 0.72f, 0.022f, p.z * 0.45f); };
        const int side = i ? mPaper : mTactile;
        b.quad(a, c, in(c), in(a), i ? mPaper : mSignLight, 0, 0, 1, 1);
        b.quad(d, e, in(e), in(d), i ? mPaper : mSignLight, 0, 0, 1, 1);
        b.quad(c, d, in(d), in(c), side, 0, 0, 1, 1);
        b.quad(e, a, in(a), in(e), side, 0, 0, 1, 1);
        b.quad(in(a), in(c), in(d), in(e), side, 0, 0, 1, 1);
    });
    code(CityKind::StopSign, "stop", [](MeshBuilder& b) {
        b.box(Vec3(-0.025f, 0, -0.022f), Vec3(0.025f, 2.95f, 0.0f), mMetal);
        const float r = 0.40f, y = 2.52f;
        for (int k = 0; k < 8; ++k) {
            const float a0 = kPi * (0.125f + 0.25f * float(k)), a1 = a0 + 0.25f * kPi;
            const auto uvAt = [&](float a, float* q) { q[0] = 1.5f + 0.5f * std::cos(a); q[1] = 0.5f + 0.5f * std::sin(a); };
            float uv[6] = {1.5f, 0.5f, 0, 0, 0, 0};
            uvAt(a0, uv + 2);
            uvAt(a1, uv + 4);
            const Vec3 p0(r * std::cos(a0), y + r * std::sin(a0), 0.006f), p1(r * std::cos(a1), y + r * std::sin(a1), 0.006f);
            b.triangle(Vec3(0, y, 0.006f), p0, p1, mSign, uv);
            const Vec3 q(0, 0, -0.008f);
            b.triangle(Vec3(0, y, -0.002f), p1 + q, p0 + q, mMetal, uv);
        }
    });
    code(CityKind::MailPost, "buzon de poste", [](MeshBuilder& b) {
        b.box(Vec3(-0.05f, 0, -0.05f), Vec3(0.05f, 1.02f, 0.05f), mWood);
        b.box(Vec3(-0.085f, 1.02f, -0.24f), Vec3(0.085f, 1.12f, 0.24f), mNewsBox);
        b.cylinder(Vec3(0, 1.12f, -0.24f), Vec3(0, 1.12f, 0.24f), 0.085f, 0.085f, 16, mNewsBox, true);
        b.box(Vec3(0.088f, 1.10f, -0.05f), Vec3(0.096f, 1.26f, -0.03f), mCone);
    });

    // Marcas viales, a un par de milímetros del asfalto.
    const float lift = 0.004f;
    code(CityKind::Dash, "linea discontinua", [lift](MeshBuilder& b) { b.panel(Vec3(-0.06f, lift, 1.5f), X, -Z, 0.12f, 3.0f, mPaintWhite); });
    code(CityKind::StopLine, "linea de detencion", [lift](MeshBuilder& b) { b.panel(Vec3(-0.5f, lift, 0.2f), X, -Z, 1.0f, 0.4f, mPaintWhite); });
    code(CityKind::Crossing, "paso de peatones", [lift](MeshBuilder& b) { b.panel(Vec3(-0.25f, lift, 1.5f), X, -Z, 0.5f, 3.0f, mPaintWhite); });

    // Azoteas y playa.
    code(CityKind::RoofBox, "caseton", [](MeshBuilder& b) {
        b.box(Vec3(-1.6f, 0, -2.1f), Vec3(1.6f, 2.7f, 2.1f), mConcrete, 2, 63 & ~4);
        b.box(Vec3(-1.75f, 2.7f, -2.25f), Vec3(1.75f, 2.85f, 2.25f), mTrim);
        b.box(Vec3(-0.45f, 0, 2.1f), Vec3(0.45f, 2.05f, 2.13f), mDark);
    });
    code(CityKind::Tank, "deposito", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 1.4f, 0), Vec3(0, 3.6f, 0), 1.15f, 1.15f, 22, mWood);
        b.cylinder(Vec3(0, 3.6f, 0), Vec3(0, 4.3f, 0), 1.25f, 0.05f, 22, mDark);
        for (float y : {1.7f, 2.5f, 3.3f}) b.cylinder(Vec3(0, y, 0), Vec3(0, y + 0.05f, 0), 1.17f, 1.17f, 22, mDark);
        for (float x : {-0.75f, 0.75f}) for (float z : {-0.75f, 0.75f}) b.cylinder(Vec3(x, 0, z), Vec3(x, 1.4f, z), 0.05f, 0.05f, 6, mDark);
        b.box(Vec3(-1.0f, 1.32f, -1.0f), Vec3(1.0f, 1.4f, 1.0f), mDark);
    });
    code(CityKind::Antenna, "antena", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 4.2f, 0), 0.03f, 0.02f, 6, mPole);
        for (int k = 0; k < 6; ++k) b.cylinder(Vec3(-0.5f + 0.05f * float(k), 2.8f + 0.22f * float(k), 0), Vec3(0.5f - 0.05f * float(k), 2.8f + 0.22f * float(k), 0), 0.008f, 0.008f, 4, mPole);
    });
    code(CityKind::Umbrella, "sombrilla", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, -0.2f, 0), Vec3(0.12f, 2.35f, 0), 0.022f, 0.022f, 7, mPlate);
        const Vec3 top(0.125f, 2.45f, 0);
        for (int k = 0; k < 8; ++k) {
            const float a0 = 2 * kPi * float(k) / 8, a1 = 2 * kPi * float(k + 1) / 8, R = 1.15f;
            const Vec3 p0 = Vec3(0.125f + R * std::cos(a0), 2.02f, R * std::sin(a0)), p1 = Vec3(0.125f + R * std::cos(a1), 2.02f, R * std::sin(a1));
            const float uv[6] = {0, 0, 1, 0, 0.5f, 1};
            b.triangle(p1, p0, top, k % 2 ? mCanvas : mCanvasWhite, uv);
            b.quad(p0 - Y * 0.13f, p0, p1, p1 - Y * 0.13f, k % 2 ? mCanvas : mCanvasWhite, 0, 0, 1, 1);
        }
    });
    code(CityKind::Lounger, "tumbona", [](MeshBuilder& b) {
        b.box(Vec3(-0.32f, 0.28f, -0.4f), Vec3(0.32f, 0.33f, 0.95f), mCanvas);
        b.quad(Vec3(-0.32f, 0.33f, -0.4f), Vec3(0.32f, 0.33f, -0.4f), Vec3(0.32f, 0.86f, -0.92f), Vec3(-0.32f, 0.86f, -0.92f), mCanvas, 0, 0, 1, 1);
        b.quad(Vec3(0.32f, 0.30f, -0.4f), Vec3(-0.32f, 0.30f, -0.4f), Vec3(-0.32f, 0.83f, -0.94f), Vec3(0.32f, 0.83f, -0.94f), mCanvas, 0, 0, 1, 1);
        for (float x : {-0.3f, 0.27f}) for (float z : {-0.35f, 0.85f}) b.box(Vec3(x, 0, z), Vec3(x + 0.03f, 0.28f, z + 0.03f), mPlate);
    });
    code(CityKind::Lifeguard, "caseta de socorrista", [](MeshBuilder& b) {
        for (float x : {-1.5f, 1.5f}) for (float z : {-1.4f, 1.4f}) b.cylinder(Vec3(x * 1.15f, 0, z * 1.1f), Vec3(x, 1.7f, z), 0.09f, 0.09f, 8, mWood);
        b.box(Vec3(-2.3f, 1.7f, -2.0f), Vec3(2.3f, 1.84f, 2.6f), mWood);
        b.box(Vec3(-1.5f, 1.84f, -1.6f), Vec3(1.5f, 4.0f, 1.0f), mPlaster, 2);
        b.box(Vec3(-1.1f, 2.6f, 1.0f), Vec3(1.1f, 3.6f, 1.02f), mShop);
        b.box(Vec3(-2.0f, 4.0f, -2.0f), Vec3(2.0f, 4.14f, 2.3f), mPlasterWhite, 2);
        b.box(Vec3(-1.52f, 3.72f, -1.62f), Vec3(1.52f, 3.86f, 1.03f), mCanvas);
        for (float x : {-2.25f, 2.2f}) {
            b.box(Vec3(x, 2.75f, -2.0f), Vec3(x + 0.05f, 2.82f, 2.55f), mPlasterWhite);
            for (float z = -2.0f; z < 2.6f; z += 1.12f) b.box(Vec3(x, 1.84f, z), Vec3(x + 0.05f, 2.8f, z + 0.05f), mPlasterWhite);
        }
        for (int k = 0; k < 8; ++k) b.box(Vec3(-0.6f, 0.2f * float(k), 2.6f + 0.28f * float(7 - k)), Vec3(0.6f, 0.2f * float(k) + 0.05f, 2.9f + 0.28f * float(7 - k)), mWood);
    });
    code(CityKind::BusStop, "parada", [](MeshBuilder& b) {
        for (float x : {-1.9f, 1.9f}) b.box(Vec3(x - 0.04f, 0, -0.75f), Vec3(x + 0.04f, 2.5f, -0.67f), mDark);
        b.box(Vec3(-2.1f, 2.5f, -0.85f), Vec3(2.1f, 2.6f, 0.75f), mDark);
        b.quad(Vec3(-1.86f, 0.25f, -0.72f), Vec3(1.86f, 0.25f, -0.72f), Vec3(1.86f, 2.35f, -0.72f), Vec3(-1.86f, 2.35f, -0.72f), mGlass, 0, 0, 1, 1);
        b.box(Vec3(-1.3f, 0.44f, -0.55f), Vec3(1.3f, 0.49f, -0.12f), mWood);
        for (float x : {-1.0f, 1.0f}) b.box(Vec3(x - 0.03f, 0, -0.4f), Vec3(x + 0.03f, 0.44f, -0.3f), mDark);
        b.box(Vec3(1.95f, 0.3f, -0.7f), Vec3(2.07f, 2.2f, 0.6f), mDark);
        b.quad(Vec3(1.94f, 0.4f, 0.5f), Vec3(1.94f, 0.4f, -0.6f), Vec3(1.94f, 2.1f, -0.6f), Vec3(1.94f, 2.1f, 0.5f), mNeonWhite, 0, 0, 1, 1);
    });
    code(CityKind::Table, "mesa de terraza", [](MeshBuilder& b) {
        b.cylinder(Vec3(0, 0.72f, 0), Vec3(0, 0.75f, 0), 0.38f, 0.38f, 20, mPlasterWhite, true);
        b.cylinder(Vec3(0, 0.02f, 0), Vec3(0, 0.72f, 0), 0.03f, 0.03f, 8, mDark);
        b.cylinder(Vec3(0, 0, 0), Vec3(0, 0.03f, 0), 0.24f, 0.22f, 16, mDark, true);
    });

    std::ifstream listed(folder + "/coches/listos/coches.txt"); // los de verdad (tools/coches_descarga.py)
    const bool real = bool(listed);
    for (int i = 0; i < 12 && !real; ++i) code(CityKind::Car, i % 6 == 5 ? "taxi" : "coche " + std::to_string(i), [i](MeshBuilder& b) { car(b, i); });
    for (int i : real ? std::vector<int>() : cat.of(CityKind::Car)) { // (mismas medidas que en car())
        CityMould& m = cat.moulds[size_t(i)];
        const int kind = (i - cat.of(CityKind::Car)[0]) % 6;
        const float hood = (const float[]){0.80f, 1.00f, 0.86f, 0.68f, 1.05f, 0.84f}[kind], tail = (const float[]){0.92f, 1.10f, 0.98f, 0.84f, 1.10f, 0.95f}[kind];
        m.front = Vec3(0.62f, hood - 0.16f - 0.115f, m.hi.z - 0.012f);
        m.rear = Vec3(0.62f, tail - 0.06f - 0.137f, m.lo.z + 0.006f);
    }
    code(CityKind::GrassPatch, "mata de cesped", [](MeshBuilder& b) {
        Dice d{0xE5000u};
        for (int k = 0; k < 3000; ++k) {
            const Vec3 p(d(-0.5f, 0.5f), 0, d(-0.5f, 0.5f));
            const float a = d(0, 2 * kPi), h = d(0.022f, 0.060f) * (d.chance(0.06f) ? 1.9f : 1.0f), w = d(0.0016f, 0.0032f), l = d(0, 0.6f) * h, e = d(0, 2 * kPi);
            const Vec3 side(std::cos(a) * w, 0, std::sin(a) * w), tip = p + Vec3(std::cos(e) * l, h, std::sin(e) * l);
            const float uv[6] = {0, 0, 1, 0, 0.5f, 1};
            b.triangle(p - side, p + side, tip, mBlades, uv);
        }
    });

    // Suelos: un metro cuadrado (o un metro de bordillo) que se estira; la textura va en metros del mundo.
    const auto ground = [&](CityKind kind, const char* name, int mat, int surface) {
        CityMould& m = code(kind, name, [mat](MeshBuilder& b) { b.box(Vec3(-0.5f, -1, -0.5f), Vec3(0.5f, 0, 0.5f), mat, 1, 63 & ~4); });
        m.surface = surface;
    };
    ground(CityKind::Unit, "asfalto", mGroundRoad, 0);
    ground(CityKind::Unit, "acera", mGroundWalk, 1);
    ground(CityKind::Unit, "arena", mGroundSand, 2);
    ground(CityKind::Unit, "cesped", mGroundGrass, 3);
    ground(CityKind::Unit, "adoquin", mGroundBrick, 4);
    ground(CityKind::Unit, "bordillo", mConcrete, 5);
    ground(CityKind::Unit, "mar", mGroundSea, 6);

    // El bordillo de Florida (tipo F): canaleta de hormigón en pendiente, tabica algo tumbada y canto redondeado. De un metro, a lo
    // largo de z; la calzada queda hacia +x y la acera empieza en x = -0.18.
    const float prof[][2] = {{0.50f, 0.006f}, {0.06f, -0.018f}, {0.030f, -0.012f}, {0.012f, 0.010f}, {-0.012f, 0.105f}, {-0.020f, 0.128f}, {-0.034f, 0.144f}, {-0.052f, 0.152f}, {-0.18f, 0.154f}};
    const int points = int(std::size(prof));
    const auto profileNormal = [&](int k) {
        const int a = std::max(k - 1, 0), c = std::min(k + 1, points - 1);
        return normalize(Vec3(prof[a][1] - prof[c][1], prof[a][0] - prof[c][0], 0)); // (hacia fuera: de derecha a izquierda, la normal mira arriba)
    };
    code(CityKind::Kerb, "bordillo", [&](MeshBuilder& b) {
        for (int k = 0; k + 1 < points; ++k) {
            const Vec3 a(prof[k][0], prof[k][1], 0.5f), c(prof[k + 1][0], prof[k + 1][1], 0.5f), L(0, 0, -1.0f);
            Vec3 na = profileNormal(k), nc = profileNormal(k + 1);
            na.x = -na.x; nc.x = -nc.x;
            const float uv[6] = {0, 0, 1, 0, 1, 1};
            const Vec3 p0[3] = {a, a + L, c + L}, n0[3] = {na, na, nc}, p1[3] = {a, c + L, c}, n1[3] = {na, nc, nc};
            b.triangleSmooth(p0, n0, uv, mGroundKerb);
            b.triangleSmooth(p1, n1, uv, mGroundKerb);
        }
    });
    // La esquina: el mismo perfil en un cuarto de vuelta de radio kCityCorner, y la acera de dentro. El centro del arco, en el origen;
    // la calle, hacia +x +z.
    code(CityKind::Corner, "esquina", [&](MeshBuilder& b) {
        const int n = 18;
        for (int s = 0; s < n; ++s) {
            const float a0 = 0.5f * kPi * float(s) / n, a1 = 0.5f * kPi * float(s + 1) / n;
            const Vec3 d0(std::cos(a0), 0, std::sin(a0)), d1(std::cos(a1), 0, std::sin(a1));
            const auto at = [&](const Vec3& d, int k) { return d * (kCityCorner + prof[k][0]) + Y * prof[k][1]; };
            const auto nor = [&](const Vec3& d, int k) { const Vec3 q = profileNormal(k); return normalize(d * -q.x + Y * q.y); };
            const float uv[6] = {0, 0, 1, 0, 1, 1};
            for (int k = 0; k + 1 < points; ++k) {
                const Vec3 p0[3] = {at(d0, k), at(d0, k + 1), at(d1, k + 1)}, n0[3] = {nor(d0, k), nor(d0, k + 1), nor(d1, k + 1)}, p1[3] = {at(d0, k), at(d1, k + 1), at(d1, k)}, n1[3] = {nor(d0, k), nor(d1, k + 1), nor(d1, k)};
                b.triangleSmooth(p0, n0, uv, mGroundKerb);
                b.triangleSmooth(p1, n1, uv, mGroundKerb);
            }
            b.triangle(Vec3(0, 0.15f, 0), d1 * (kCityCorner - 0.18f) + Y * 0.15f, d0 * (kCityCorner - 0.18f) + Y * 0.15f, mGroundWalk, uv);
        }
    });
    code(CityKind::Tactile, "pavimento tactil", [](MeshBuilder& b) { // botones de aviso, en el paso de peatones
        b.box(Vec3(-0.75f, 0, -0.30f), Vec3(0.75f, 0.010f, 0.30f), mTactile, 1, 63 & ~4);
        for (int i = 0; i < 24; ++i) for (int j = 0; j < 9; ++j) {
            const Vec3 p(-0.72f + 0.0626f * float(i), 0.010f, -0.25f + 0.0625f * float(j));
            b.cylinder(p, p + Y * 0.006f, 0.013f, 0.009f, 6, mTactile, true);
        }
    });

    // Piezas escaneadas.
    struct Scan { CityKind kind; const char* asset; std::vector<const char*> nodes; bool floor; };
    const std::vector<Scan> scans = {
        {CityKind::Hydrant, "fire_hydrant", {"!aged"}, true}, {CityKind::Hydrant, "fire_hydrant", {"aged"}, true},
        {CityKind::OldBin, "metal_trash_can", {"!rust"}, true}, {CityKind::OldBin, "metal_trash_can", {"rust"}, true},
        {CityKind::Cabinet, "utility_box_01", {}, true}, {CityKind::Bag, "trashbag", {}, true}, {CityKind::Carton, "cardboard_box_01", {}, true},
        {CityKind::Barrier, "concrete_road_barrier", {}, true}, {CityKind::Manhole, "water_manhole_cover", {}, false},
        {CityKind::Bench, "modular_street_seating", {"seat", "seat_back", "legs_single", "back_support", "arm_rest_01", "crossbar", "suspended_support_01", "!seat_bench", "!connector", "!legs_double", "!suspended_support_02"}, true},
        {CityKind::Aircon, "exterior_aircon_unit", {"!rusted"}, true}, {CityKind::Aircon, "exterior_aircon_unit", {"rusted"}, true},
        {CityKind::Duct, "modular_airduct_rectangular_01", {"double_01", "splitter"}, true},
        {CityKind::Camera, "security_camera_01", {}, false},
        {CityKind::Chair, "plastic_monobloc_chair_01", {}, true},
        {CityKind::ParkedCar, "covered_car", {}, true}, {CityKind::Buoy, "lifebuoy", {}, true}, {CityKind::Lamp, "street_lamp_01", {}, true},
    };
    std::vector<Mesh> loaded(scans.size());
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < int(scans.size()); ++i) {
        std::string e;
        loaded[size_t(i)].gpuOnly = loaded[size_t(i)].allPbr = true;
        if (!loaded[size_t(i)].load(folder + "/" + scans[size_t(i)].asset + "/" + scans[size_t(i)].asset + ".gltf", e))
#pragma omp critical
            error += e + "\n";
    }
    for (size_t i = 0; i < scans.size(); ++i) {
        const Scan& s = scans[i];
        if (!loaded[i].triangleCount()) continue;
        const auto wanted = [&](const std::string& n) {
            bool any = false, yes = false;
            for (const char* k : s.nodes) {
                if (k[0] == '!') {
                    if (n.find(k + 1) != std::string::npos) return false;
                } else {
                    any = true;
                    yes |= n.find(k) != std::string::npos;
                }
            }
            return !any || yes;
        };
        MeshBuilder probe;
        probe.append(loaded[i], wanted, Vec3(0, 0, 0), 0, 1, 0);
        const Vec3 c = (probe.lo + probe.hi) * 0.5f;
        MeshBuilder b;
        b.append(loaded[i], wanted, Vec3(-c.x, s.floor ? -probe.lo.y : 0, -c.z), 0, 1, 0);
        const Vec3 lo = b.lo, hi = b.hi;
        std::vector<Mesh::Material> mats = loaded[i].materials();
        loaded[i] = Mesh();
        for (Mesh::Material& m : mats) {
            m.alphaTest = false;
            if (m.name.find("_bulb") != std::string::npos || (m.name.find("lamp") != std::string::npos && m.name.find("glass") != std::string::npos)) {
                m.kind = kNeon;
                m.param = 1;
                m.emission = Vec3(1.0f, 0.62f, 0.32f) * 16.0f;
            }
        }
        CityMould& m = add(s.kind, s.asset, b.finish(std::move(mats)), lo, hi, true);
        if (s.kind == CityKind::Lamp) {
            m.lamps = {Vec3(0, 3.35f, 0)};
            m.lampColor = Vec3(1.0f, 0.62f, 0.32f) * 8.0f;
            m.lampRadius = 0.10f;
        }
    }
    // Edificios, árboles y objetos reales (tools/modelos_prepara.py).
    struct Real { std::string name, kind; int often; Mesh mesh; };
    std::vector<Real> reals;
    {
        std::ifstream list(folder + "/listos/lista.txt");
        for (Real r; list >> r.name >> r.kind >> r.often;) {
            // Piezas sueltas que no sirven solas: postes de valla, esquinas, trozos de poste.
            static const std::vector<std::string> kSkip = {"valla_madera_0", "valla_madera_3", "valla_madera_5", "valla_madera_9", "follaje_0", "barreras_0", "local_grafiti"};
            const auto starts = [&](const char* p) { return r.name.rfind(p, 0) == 0; };
            if (std::find(kSkip.begin(), kSkip.end(), r.name) != kSkip.end() || (starts("modular_chainlink") && r.name != "modular_chainlink_fence_3") ||
                (starts("modular_electricity") && r.name.back() > '2')) continue;
            reals.push_back(r);
        }
    }
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < int(reals.size()); ++i) {
        std::string e;
        reals[size_t(i)].mesh.gpuOnly = reals[size_t(i)].mesh.allPbr = true;
        reals[size_t(i)].mesh.load(folder + "/listos/" + reals[size_t(i)].name + ".glb", e);
    }
    static const std::map<std::string, CityKind> kinds = {{"Casa", CityKind::House}, {"Local", CityKind::Shop}, {"Pisos", CityKind::Apartment}, {"Arbol", CityKind::Tree}, {"ArbolFlor", CityKind::FlowerTree},
        {"Mata", CityKind::Understory}, {"Hierba", CityKind::Weed}, {"Banco", CityKind::Bench}, {"Contenedor", CityKind::Dumpster}, {"Cubo", CityKind::Wheelie}, {"Mesa", CityKind::Picnic}, {"Carrito", CityKind::FoodCart},
        {"Obra", CityKind::RoadWorks}, {"Refrescos", CityKind::Vending}, {"Prensa", CityKind::NewsBox}, {"Valla", CityKind::FencePanel}, {"Alambrada", CityKind::ChainPanel}, {"Poste", CityKind::PowerPole},
        {"Anuncio", CityKind::Billboard}, {"Barca", CityKind::Boat}, {"Armario", CityKind::Cabinet}};
    bool cleared[size_t(CityKind::Count)] = {};
    for (Real& r : reals) {
        const auto it = kinds.find(r.kind);
        if (!r.mesh.triangleCount() || it == kinds.end()) continue;
        std::vector<Mesh::Material> mats = r.mesh.materials();
        for (Mesh::Material& m : mats) {
            if (r.name == "nave_ladrillo" || r.name == "casa_mural") m.normalScale *= 0.35f; // su relieve viene exagerado
            m.leaf = m.name.rfind("hoja", 0) == 0 || (r.kind == "Mata" || r.kind == "Hierba");
            m.emission = Vec3(0, 0, 0);
            m.emissiveTextureData.clear();
            if (r.kind == "Casa" && m.name.rfind("vidrio", 0) != 0 && m.name.find("Glass") == std::string::npos) {
                const bool roofing = m.name.find("Roof") != std::string::npos || m.name.find("roof") != std::string::npos;
                const float bright = std::max({m.kd.x, m.kd.y, m.kd.z});
                const bool sheet = r.name == "casa_verde" && (roofing || (m.textureData.empty() && m.kd.y > 1.6f * m.kd.x));
                if (sheet) { m.kind = 12; m.param = 1; m.textureData.clear(); }
                else if (!roofing && bright > 0.3f) m.kind = 12;
            }
            if (r.kind == "ArbolFlor" && m.leaf) m.kd = Vec3(2.7f, 0.30f, 0.16f); // el árbol morado, hecho flamboyán
            if (r.name == "casa_porche" && m.textureData.empty() && m.kd.x > 0.5f && m.kd.y < 0.3f) m.kd = Vec3(0.03f, 0.035f, 0.04f);
        }
        const float scale = r.kind == "Poste" ? 1.55f : 1.0f;
        MeshBuilder b;
        b.append(r.mesh, [](const std::string&) { return true; }, Vec3(0, 0, 0), 0, scale, 0);
        r.mesh = Mesh();
        const Vec3 lo = b.lo, hi = b.hi;
        // Donde hay uno de verdad sobran los hechos por código (los edificios se mezclan).
        const CityKind kind = it->second;
        auto& list = cat.byKind[size_t(kind)];
        if (!cleared[size_t(kind)] && kind != CityKind::House && kind != CityKind::Shop && kind != CityKind::Apartment && kind != CityKind::Tree) list.clear();
        cleared[size_t(kind)] = true;
        add(kind, r.name, b.finish(std::move(mats)), lo, hi, true);
        const int id = list.back(), often = r.often * (kind == CityKind::House ? 4 : kind == CityKind::Shop ? 2 : kind == CityKind::Apartment ? 2 : 1);
        for (int k = 1; k < often; ++k) list.push_back(id);
    }
    // Los coches de verdad: cuántos hay de cada uno lo dice la lista (en la calle hay más utilitarios que descapotables).
    struct RealCar { std::string name; int tint; Vec3 front, rear; Mesh mesh; };
    std::vector<RealCar> cars;
    for (RealCar c; listed >> c.name >> c.tint >> c.front.x >> c.front.y >> c.front.z >> c.rear.x >> c.rear.y >> c.rear.z;) cars.push_back(c);
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < int(cars.size()); ++i) {
        std::string e;
        cars[size_t(i)].mesh.gpuOnly = cars[size_t(i)].mesh.allPbr = true;
        cars[size_t(i)].mesh.load(folder + "/coches/listos/" + cars[size_t(i)].name + ".glb", e);
    }
    for (RealCar& c : cars) {
        if (!c.mesh.triangleCount()) continue;
        std::vector<Mesh::Material> mats = c.mesh.materials();
        for (Mesh::Material& m : mats) {
            m.alphaTest = false;
            if (m.name.find("hrome") != std::string::npos || m.name.find("hrom") != std::string::npos) { m.metallic = 1; m.roughness = std::min(m.roughness, 0.06f); m.roughTextureData.clear(); }
            if (m.name == "chapa") {
                m.kind = kPaint;
                m.param = m.textureData.empty() ? 0.0f : 1.0f; // 1: el alfa dice qué es chapa
                m.roughness = 0.06f;
                m.metallic = 0;
                m.roughTextureData.clear();
                m.normalTextureData.clear();
                m.normalScale = 0;
            }
            m.emission = Vec3(0, 0, 0);
            m.emissiveTextureData.clear();
            if (m.name == "main_frame") { // su mapa de metal volvía la chapa un espejo a manchas
                m.metallic = 0;
                m.roughTextureData.clear();
                m.kind = kPaint;
                m.param = 2;
            }
        }
        MeshBuilder b;
        b.append(c.mesh, [](const std::string&) { return true; }, Vec3(0, 0, 0), 0, 1, 0);
        c.mesh = Mesh();
        const Vec3 lo = b.lo, hi = b.hi;
        const CityKind kind = c.name == "autobus" ? CityKind::Bus : c.name == "vespa" ? CityKind::Moto : CityKind::Car;
        CityMould& m = add(kind, c.name, b.finish(std::move(mats)), lo, hi, true);
        m.surface = c.tint;
        m.front = c.front;
        m.rear = c.rear.z > lo.z + 0.45f ? Vec3(c.rear.x, c.rear.y, lo.z + 0.05f) : c.rear;
        static const std::map<std::string, int> often = {{"bmw_1", 4}, {"civic", 4}, {"evoque", 4}, {"grand_cherokee", 4}, {"mercedes_e", 4}, {"mercedes_a45", 3}, {"audi_rs5", 3}, {"tesla_3", 4},
            {"sprinter", 2}, {"taxi", 3}, {"chevrolet_s10", 3}, {"bmw_e30", 2}, {"mustang", 2}, {"challenger", 2}};
        const auto it = often.find(c.name);
        auto& list = cat.byKind[size_t(kind)];
        const int id = list.back();
        for (int k = 1; it != often.end() && k < it->second; ++k) list.push_back(id);
    }
    // El deportivo de la plataforma, como un coche más.
    Mesh sport;
    sport.gpuOnly = sport.allPbr = true;
    std::string sportError;
    if (sport.load(carFile, sportError)) {
        for (Mesh::Material& m : sport.editMaterials())
            if (m.clearcoat) {
                m.kind = kPaint;
                m.kd = Vec3(1, 1, 1);
                m.textureData.clear();
                m.roughness = 0.05f;
                m.metallic = 0;
                m.roughTextureData.clear();
            }
        const Vec3 a = sport.boundsMin(), c = sport.boundsMax();
        MeshBuilder b;
        std::vector<Mesh::Material> mats = sport.materials();
        b.append(sport, [](const std::string&) { return true; }, Vec3(-0.5f * (a.x + c.x), -a.y, -0.5f * (a.z + c.z)), 0, 1, 0);
        const Vec3 lo = b.lo, hi = b.hi;
        CityMould& m = add(CityKind::Car, "deportivo", b.finish(std::move(mats)), lo, hi, true);
        m.front = Vec3(0.66f * hi.x, 0.5f * hi.y, hi.z - 0.35f);
        m.rear = Vec3(0.6f * hi.x, 0.58f * hi.y, lo.z + 0.04f);
    }
    return true;
}
