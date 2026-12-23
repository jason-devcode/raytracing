// Materiales de superficie: agua, mosaico, mallas (texturas, mapas de normales) y
// el despachador shadeSurface().
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- sombreado

// Agua: normal de las olas (filtrada), Fresnel, color de agua y espuma (como shadeWater()).
void shadeWater(inout Hit h, vec3 rd, float coneWidth) {
    float time = F.sunTime.w, amp = F.p1.x;
    h.n = oceanNormal(h.pos.xz, time, amp, coneWidth);
    float cosI = clamp(-dot(rd, h.n), 0.0, 1.0);
    float m = 1.0 - cosI, m2 = m * m;
    h.refl = 0.02 + 0.98 * m2 * m2 * m;
    float crest = clamp(oceanHeight(h.pos.xz, time, amp) / (kWaveAmp * amp), -1.0, 1.0);
    h.albedo = mix(vec3(0.008, 0.035, 0.055), vec3(0.02, 0.10, 0.11), 0.5 + 0.5 * crest); // azul verdoso de mar abierto
    float foam = clamp((crest - 0.72) / 0.25, 0.0, 1.0);
    foam *= foam;
    h.albedo = mix(h.albedo, vec3(0.85, 0.9, 0.92), foam * 0.45);
    h.refl *= 1.0 - foam;
}

// Mosaico de azulejos (como los de un baño o una cocina): teselas de colores con juntas de
// cemento. Cada tesela tiene su color y una ligera inclinación aleatoria (el vidriado nunca
// es plano del todo), así que refleja las luces a trozos. Como el tablero del suelo, se
// filtra con el ray cone: a lo lejos las juntas se funden en el color medio en vez de
// parpadear.
const vec3 kTilePalette[6] = vec3[6](vec3(0.04, 0.18, 0.45), vec3(0.08, 0.35, 0.65), vec3(0.15, 0.55, 0.75),
                                     vec3(0.75, 0.82, 0.88), vec3(0.9, 0.92, 0.94), vec3(0.05, 0.4, 0.45));
void shadeMosaic(inout Hit h, vec3 rd, float coneWidth) {
    const float tile = 0.2;   // lado de la tesela (unidades del mundo)
    const float grout = 0.07; // media junta, en fracción de tesela
    vec3 an = abs(h.n);
    // Coordenadas sobre la cara: la de arriba usa xz; los laterales, la horizontal y la altura.
    vec2 uv = an.y > 0.5 ? h.pos.xz : (an.x > 0.5 ? h.pos.zy : h.pos.xy);
    vec3 t1 = an.y > 0.5 ? vec3(1, 0, 0) : (an.x > 0.5 ? vec3(0, 0, 1) : vec3(1, 0, 0));
    vec3 t2 = an.y > 0.5 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec2 g = uv / tile, cell = floor(g), f = g - cell;
    float graze = max(abs(dot(rd, h.n)), 0.15);
    float w = coneWidth / (tile * graze);         // huella del píxel, en teselas
    float far = clamp(w * 2.0 - 0.5, 0.0, 1.0);   // 1 = muchas teselas por píxel
    // Dentro de la tesela (lejos de la junta), con un borde tan suave como el píxel.
    vec2 e = min(f, 1.0 - f);
    vec2 inside = clamp((e - grout) / max(w, 1e-3) + 0.5, 0.0, 1.0);
    float tileMask = mix(inside.x * inside.y, (1.0 - 2.0 * grout) * (1.0 - 2.0 * grout), far);
    uint hsh = texMix(uint(int(cell.x)) * 0x8da6b343u ^ uint(int(cell.y)) * 0xd8163841u ^ (an.y > 0.5 ? 0u : 0x51ed27u));
    vec3 tileCol = kTilePalette[hsh % 6u] * (0.85 + 0.3 * float((hsh >> 8) & 255u) / 255.0);
    vec3 avgCol = vec3(0);
    for (int i = 0; i < 6; ++i) avgCol += kTilePalette[i];
    tileCol = mix(tileCol, avgCol / 6.0, far);
    h.albedo = mix(vec3(0.55, 0.55, 0.52), tileCol, tileMask);
    h.refl = mix(0.02, 0.22, tileMask); // vidriado brillante, junta mate
    vec2 tilt = (vec2(float((hsh >> 16) & 255u), float((hsh >> 24) & 255u)) / 255.0 - 0.5) * 0.08 * (1.0 - far) * tileMask;
    h.n = normalize(h.n + t1 * tilt.x + t2 * tilt.y);
}



// Material de una malla (.mtl o glTF): color, reflectividad y emisión, la textura de color
// y el mapa de normales.
//
// El nivel de mip sale del tamaño del ray cone (Ray Tracing Gems, cap. 20):
//   nivel = base del triángulo + log2(ancho del cono en el objeto) - log2(|cos| del ángulo)
//           + 0.5·log2(texels de la textura) + 0.5·log2(cuánto se repite la textura)
// La base, 0.5·log2(área UV / área del triángulo), dice cuánta UV cabe en una unidad de
// superficie; el último término es el determinante de la transformación de UV del material
// (una textura repetida x30 tiene 30 veces más texels por unidad en cada eje).
float textureLodFor(float coneTerm, vec2 texSize, vec4 tu, vec4 tv) {
    float det = abs(tu.x * tv.y - tu.y * tv.x);
    return coneTerm + 0.5 * log2(texSize.x * texSize.y * max(det, 1e-12));
}

void shadeMeshMaterial(inout Hit h, vec3 rd, float coneWidth) {
    TriInfo ti = triInfo[h.tri];
    if (ti.material < 0) return;
    Material m = materials[ti.material];
    h.albedo = m.kdLayer.rgb;
    h.refl = m.params.x;
    h.emission = m.emission.rgb;
    h.glass = m.emission.w > 0.5;
    float cosT = max(abs(dot(h.n, rd)), 0.05);
    // Pintura con barniz: el barniz es un dieléctrico, refleja según el ángulo (Fresnel,
    // Schlick con el ~5 % de un barniz de frente). De frente se ve el color de la pintura y en
    // los bordes, el reflejo; con una reflectividad fija el rojo salía rosa de día (el cielo
    // claro reflejado encima).
    if (m.params.w > 0.5) h.refl = 0.05 + 0.95 * pow(1.0 - cosT, 5.0) * min(1.0, m.params.x / 0.35);
    float coneTerm = ti.lodBase + log2(max(coneWidth, 1e-7) / h.scale) - log2(cosT);
    vec3 uv1 = vec3(h.uv, 1.0);
    if (m.kdLayer.w >= 0.0) {
        vec2 uv = vec2(dot(m.baseU.xyz, uv1), dot(m.baseV.xyz, uv1));
        float lod = textureLodFor(coneTerm, vec2(textureSize(textures, 0).xy), m.baseU, m.baseV);
        h.albedo *= textureLod(textures, vec3(uv, m.kdLayer.w), lod).rgb;
    }
    if (m.params.y >= 0.0 && F.lightInfo.y != 0) {
        // Mapa de normales: cada texel es una normal en el "espacio tangente" de la superficie
        // (x hacia donde crece u, y hacia donde crece v, z hacia fuera). Con la tangente T, la
        // bitangente B y la normal N se pasa al mundo: n = x·T + y·B + z·N.
        vec2 uv = vec2(dot(m.normalU.xyz, uv1), dot(m.normalV.xyz, uv1));
        float lod = textureLodFor(coneTerm, vec2(textureSize(normalMaps, 0).xy), m.normalU, m.normalV);
        vec3 tn = textureLod(normalMaps, vec3(uv, m.params.y), lod).xyz * 2.0 - 1.0;
        tn.xy *= m.params.z;
        vec3 N = h.n;
        vec3 T = h.tangent.xyz - N * dot(N, h.tangent.xyz);
        if (dot(T, T) > 1e-12) {
            T = normalize(T);
            vec3 B = cross(N, T) * h.tangent.w;
            // Si la textura está girada o estirada (transformación de UV), los ejes x e y del
            // texel ya no son T y B: son [T B] · inversa(A).
            mat2 Ai = inverse(mat2(m.normalU.x, m.normalV.x, m.normalU.y, m.normalV.y));
            vec3 T2 = T * Ai[0].x + B * Ai[0].y, B2 = T * Ai[1].x + B * Ai[1].y;
            vec3 n = normalize(tn.x * normalize(T2) + tn.y * normalize(B2) + tn.z * N);
            // Con la normal muy inclinada el reflejo podría apuntar hacia dentro: se queda la
            // de la geometría.
            if (dot(n, N) > 0.1) {
                h.coat = m.params.w > 0.5;
                h.nRefl = N;
                h.n = n;
            }
        }
    }
}

// Color y material del punto de impacto según de qué sea (mar, mosaico, malla, textura...).
void shadeSurface(inout Hit h, vec3 rd, float coneWidth) {
    if (h.kind == -1) {
        if (isValley()) shadeGrass(h, rd, coneWidth);
        else if (F.p1.x > 0.0) shadeWater(h, rd, coneWidth);
        else h.albedo = floorAlbedo(h.pos, rd, coneWidth);
    } else if (objs[h.obj].info.z == 5u) {
        shadeBlade(h, rd);
    } else if (objs[h.obj].info.z == 4u || objs[h.obj].info.z == 6u) {
        // Cristal de cuarzo, burbuja de jabón o gota de vidrio de color: la óptica está en tracePath.
        h.glass = true;
        h.albedo = vec3(1.0);
        h.refl = 0.0;
    } else if (objs[h.obj].info.z == 2u) {
        shadeMosaic(h, rd, coneWidth);
    } else if (objs[h.obj].info.z == 3u) {
        shadeMeshMaterial(h, rd, coneWidth);
    } else if (objs[h.obj].info.z == 1u) {
        // Textura procedural, pegada al objeto: se calcula en su espacio local.
        Obj o = objs[h.obj];
        vec3 uvDir = h.kind == 0 ? normalize(h.objPos) : normalize(h.objPos - o.extra.yzw);
        applyTexture(o.info.y, uvDir, h.n, rd, coneWidth, h.radius, h.albedo, h.refl);
    }
}
