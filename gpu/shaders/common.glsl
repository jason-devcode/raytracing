// Funciones compartidas por los shaders: el mar, el cielo y el suelo de tablero.
// Son la traducción a GLSL de src/ocean.h y src/raytracer.cpp de la versión CPU, con las
// mismas constantes, para que las dos versiones dibujen el mismo mundo.

const float INF = 1e30;
const float kEps = 1e-3;
const float kWaveAmp = 0.345;
const float kMaxSlope = 0.160 * 0.55 + 0.090 * 0.90 + 0.050 * 1.60 + 0.030 * 2.70 + 0.015 * 4.30;
const float kWaterLodDist = 45.0;

// ---------------------------------------------------------------- seno rápido (igual que la CPU)
float fastSin(float x) {
    float u = x * 0.15915494;
    u = u - floor(u + 0.5);
    float y = 8.0 * u - 16.0 * u * abs(u);
    return 0.225 * (y * abs(y) - y) + y;
}
float fastCos(float x) { return fastSin(x + 1.5707963); }

// ---------------------------------------------------------------- olas
// dx, dz, k, amp, speed, phase
const vec3 kWaveDirK[5] = vec3[5](vec3(0.80, 0.60, 0.55), vec3(-0.45, 0.89, 0.90), vec3(0.96, -0.28, 1.60),
                                  vec3(-0.70, -0.71, 2.70), vec3(0.20, -0.98, 4.30));
const vec3 kWaveAmpSpeedPhase[5] = vec3[5](vec3(0.160, 1.1, 0.0), vec3(0.090, 1.5, 1.7), vec3(0.050, 2.1, 4.1),
                                           vec3(0.030, 2.9, 2.3), vec3(0.015, 3.7, 5.9));
const vec3 kDetailDirK[3] = vec3[3](vec3(0.31, 0.95, 7.3), vec3(-0.88, 0.47, 11.7), vec3(0.62, -0.78, 17.9));
const vec3 kDetailAmpSpeedPhase[3] = vec3[3](vec3(0.0060, 4.9, 0.7), vec3(0.0035, 6.3, 3.3), vec3(0.0020, 8.1, 1.9));

float oceanHeight(vec2 p, float time, float amp) {
    float h = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec3 w = kWaveDirK[i], a = kWaveAmpSpeedPhase[i];
        h += a.x * amp * fastSin((p.x * w.x + p.y * w.y) * w.z + a.y * time + a.z);
    }
    return h;
}

// Normal del mar, con las ondas más finas que la huella del píxel atenuadas (ray cone).
vec3 oceanNormal(vec2 p, float time, float amp, float filterWidth) {
    float gx = 0.0, gz = 0.0;
    for (int i = 0; i < 8; ++i) {
        vec3 w = i < 5 ? kWaveDirK[i] : kDetailDirK[i - 5];
        vec3 a = i < 5 ? kWaveAmpSpeedPhase[i] : kDetailAmpSpeedPhase[i - 5];
        float arg = (p.x * w.x + p.y * w.y) * w.z + a.y * time + a.z;
        float fw = filterWidth * w.z;
        float slope = a.x * amp * w.z * fastCos(arg) / (1.0 + fw * fw);
        gx += slope * w.x;
        gz += slope * w.y;
    }
    return normalize(vec3(-gx, 1.0, -gz));
}

// Intersección rayo-mar: el mar está entre y = ±A. Pasos seguros (nunca se salta el
// primer cruce) y luego regula falsi de Illinois. LOD: lejos, plano y = 0.
float waterGap(vec3 ro, vec3 rd, float t, float time, float amp) {
    vec3 p = ro + rd * t;
    return p.y - oceanHeight(p.xz, time, amp);
}

bool intersectWater(vec3 ro, vec3 rd, float tMax, float travelled, float time, float amp, out float tHit) {
    tHit = INF;
    if (rd.y > -1e-6) return false;
    float tFlat = -ro.y / rd.y;
    float A = kWaveAmp * amp;
    if (A <= 0.0 || travelled + tFlat > kWaterLodDist) {
        tHit = tFlat;
        return tHit > kEps && tHit < tMax;
    }
    float tA = max((A - ro.y) / rd.y, 0.0), tB = (-A - ro.y) / rd.y;
    if (tA >= tMax) return false;
    float approach = 1.25 * (-rd.y + kMaxSlope * amp * length(rd.xz));
    float fA = waterGap(ro, rd, tA, time, amp);
    for (int i = 0; i < 12 && fA > 0.003 && tA < tB; ++i) {
        tA = min(tA + fA / approach, tB);
        fA = waterGap(ro, rd, tA, time, amp);
    }
    if (fA <= 0.003) {
        tHit = tA;
        return tHit > kEps && tHit < tMax;
    }
    float fB = waterGap(ro, rd, tB, time, amp);
    float t = tFlat;
    int side = 0;
    for (int i = 0; i < 4; ++i) {
        float den = fA - fB;
        t = den > 1e-7 ? tA + (tB - tA) * fA / den : 0.5 * (tA + tB);
        float f = waterGap(ro, rd, t, time, amp);
        if (f > 0.0) {
            tA = t; fA = f;
            if (side == 1) fB *= 0.5;
            side = 1;
        } else {
            tB = t; fB = f;
            if (side == -1) fA *= 0.5;
            side = -1;
        }
    }
    tHit = t;
    return tHit > kEps && tHit < tMax;
}

// ---------------------------------------------------------------- cielo y suelo

// Tablero filtrado (sólo con el mar desactivado), igual que floorAlbedo() de la CPU.
float checkerFiltered(float x, float z, float wx, float wz) {
    wx = max(wx, 1e-4);
    wz = max(wz, 1e-4);
    float ix = 2.0 * (abs(fract((x - 0.5 * wx) * 0.5) - 0.5) - abs(fract((x + 0.5 * wx) * 0.5) - 0.5)) / wx;
    float iz = 2.0 * (abs(fract((z - 0.5 * wz) * 0.5) - 0.5) - abs(fract((z + 0.5 * wz) * 0.5) - 0.5)) / wz;
    return 0.5 - 0.5 * ix * iz;
}
vec3 floorAlbedo(vec3 pos, vec3 rd, float coneWidth) {
    const vec3 dark = vec3(0.12, 0.12, 0.14), light = vec3(0.85);
    float x = pos.x * 2.0, z = pos.z * 2.0, c;
    if (coneWidth <= 0.0) {
        c = ((int(floor(x)) + int(floor(z))) & 1) != 0 ? 1.0 : 0.0;
    } else {
        float a = coneWidth / max(abs(rd.y), 1e-3), b = coneWidth;
        float hl = length(rd.xz);
        vec2 u = hl > 1e-6 ? rd.xz / hl : vec2(1, 0);
        float wx = sqrt(a * a * u.x * u.x + b * b * u.y * u.y), wz = sqrt(a * a * u.y * u.y + b * b * u.x * u.x);
        c = checkerFiltered(x, z, wx * 2.0, wz * 2.0);
    }
    return mix(dark, light, c);
}

// ---------------------------------------------------------------- el cielo horneado
//
// Lo que comparten quien lo hornea (clouds.comp) y quien lo lee (rt/sky.glsl). La textura es la
// media esfera de arriba desplegada en un cuadrado (hemioctaedro): el cenit en el centro y el
// horizonte en el borde. Reparte los texels casi por igual en todas direcciones y no tiene
// costura ni polo, donde (acimut, altura) los desperdicia.
vec2 skyEncode(vec3 d) {
    vec2 p = d.xz / (abs(d.x) + abs(d.y) + abs(d.z));
    return vec2(p.x + p.y, p.x - p.y) * 0.5 + 0.5;
}
vec3 skyDecode(vec2 uv) {
    vec2 e = uv * 2.0 - 1.0, p = vec2(e.x + e.y, e.x - e.y) * 0.5;
    return normalize(vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y));
}
const float kEarthRadius = 6360e3;
const vec3 kWind = vec3(7.0, 0.0, 3.0); // m/s: el ruido de las nubes se lee en p + kWind·t

// Dónde está ahora en la textura lo que se ve en la dirección rd, si se horneó hace age segundos
// (o para dentro de -age): el viento ha movido las nubes. Se busca el punto del rayo a la altura
// típica de las bases, que es lo que se ve desde abajo, y se deshace lo que ha avanzado. Así las
// nubes se mueven en cada fotograma, y las dos texturas que se funden coinciden aunque se
// hornearan con medio minuto de diferencia (si no, se verían dobles).
vec2 cloudCoord(vec3 rd, float age) {
    const float H = 1700.0;
    float t = 2.0 * H / (rd.y + sqrt(rd.y * rd.y + 2.0 * H / kEarthRadius)); // con la curvatura de la Tierra
    return skyEncode(rd * t + kWind * age);
}
// El mapa del tiempo (cloud_map.comp): cubre 150 km a cada lado con los texels apretados cerca de
// la cámara (la raíz cuadrada de la distancia): ~30 m a 2 km, ~240 m a 100 km.
const float kCloudMapRadius = 150000.0;
vec2 cloudMapCoord(vec2 xz) {
    vec2 e = xz / kCloudMapRadius;
    return 0.5 + 0.5 * sign(e) * sqrt(abs(e));
}
vec2 cloudMapPosition(vec2 uv) {
    vec2 s = uv * 2.0 - 1.0;
    return s * abs(s) * kCloudMapRadius;
}

float toSRGB(float c) {
    if (!(c > 0.0)) return 0.0; // también descarta NaN
    c = min(c, 1.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float pow64(float x) {
    x *= x; x *= x; x *= x; x *= x; x *= x; x *= x;
    return x;
}
