// Lectura de las texturas de las mallas: nivel de mip, mapa de normales y recorte por alfa.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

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

// La textura número layer en uv. nonuniformEXT: dos píxeles del mismo grupo pueden pedir
// texturas distintas.
vec4 sampleTexture(float layer, vec2 uv, float coneTerm, vec4 tu, vec4 tv) {
    int i = int(layer);
    float lod = textureLodFor(coneTerm, vec2(textureSize(textures[nonuniformEXT(i)], 0)), tu, tv);
    return textureLod(textures[nonuniformEXT(i)], uv, lod);
}

#ifdef RT_INTERIOR
// Lo mismo, con filtro anisótropo. De refilón, la huella del píxel sobre un suelo es estrecha y muy larga;
// con un solo nivel de mip hay que elegir el de su lado largo, y el suelo se ve borroso. Aquí se le dan a la
// GPU los dos lados y ella toma varias muestras a lo largo.
struct Footprint { vec2 across, along; }; // en UV de la malla
Footprint footprintOf(vec3 rd, vec3 n, vec4 tangent, float lodBase, float cone, float scale) {
    vec3 T = tangent.xyz - n * dot(n, tangent.xyz), flat_ = rd - n * dot(rd, n);
    float c = max(abs(dot(rd, n)), 0.05), uvPerMeter = exp2(lodBase) / scale;
    if (dot(T, T) < 1e-12 || dot(flat_, flat_) < 1e-6) return Footprint(vec2(cone * uvPerMeter, 0.0), vec2(0.0, cone * uvPerMeter));
    T = normalize(T);
    vec3 B = cross(n, T) * tangent.w, d = normalize(flat_), e = cross(n, d);
    return Footprint(vec2(dot(e, T), dot(e, B)) * (cone * uvPerMeter), vec2(dot(d, T), dot(d, B)) * (cone * uvPerMeter / c));
}
vec4 sampleGrazing(float layer, vec2 uv, Footprint f, vec4 tu, vec4 tv) {
    int i = int(layer);
    mat2 m = mat2(tu.x, tv.x, tu.y, tv.y);
    return textureGrad(textures[nonuniformEXT(i)], uv, m * f.across, m * f.along);
}
#endif

// Mapa de normales: cada texel es una normal en el "espacio tangente" de la superficie
// (x hacia donde crece u, y hacia donde crece v, z hacia fuera). Con la tangente T, la
// bitangente B y la normal N se pasa al mundo: n = x·T + y·B + z·N. Devuelve false si la
// superficie no tiene tangente o la normal sale tan inclinada que el reflejo podría apuntar
// hacia dentro: entonces se queda la de la geometría.
bool normalFromMap(Material m, vec3 uv1, float coneTerm, vec3 N, vec4 tangent, out vec3 n) {
    vec2 uv = vec2(dot(m.normalU.xyz, uv1), dot(m.normalV.xyz, uv1));
    vec3 tn = sampleTexture(m.params.y, uv, coneTerm, m.normalU, m.normalV).xyz * 2.0 - 1.0;
    tn.xy *= m.params.z;
    vec3 T = tangent.xyz - N * dot(N, tangent.xyz);
    n = N;
    if (dot(T, T) <= 1e-12) return false;
    T = normalize(T);
    vec3 B = cross(N, T) * tangent.w;
    // Si la textura está girada o estirada (transformación de UV), los ejes x e y del
    // texel ya no son T y B: son [T B] · inversa(A).
    mat2 Ai = inverse(mat2(m.normalU.x, m.normalV.x, m.normalU.y, m.normalV.y));
    vec3 T2 = T * Ai[0].x + B * Ai[0].y, B2 = T * Ai[1].x + B * Ai[1].y;
    n = normalize(tn.x * normalize(T2) + tn.y * normalize(B2) + tn.z * N);
    return dot(n, N) > 0.1;
}

#ifdef RT_INTERIOR
// Triángulos recortados por alfa (grafitis, rejillas): no son opacos para el hardware, que
// pregunta al shader en cada uno. ¿Hay material en ese punto de la textura?
//
// Las calcomanías (grafitis, pintura en la pared) no son superficies sino tinta, más o menos
// transparente: el rayo las atraviesa, se apuntan aquí y surfaceAt() las mezcla con el color de la pared
// que hay justo detrás. Recortadas al 50 % salían a mordiscos.
const int kMaxDecals = 4;
vec4 decals[kMaxDecals]; // color y opacidad
float decalT[kMaxDecals];
int decalCount = 0;
bool collectDecals = false;
bool cutoutHit(rayQueryEXT q) {
    int tri = int(objs[rayQueryGetIntersectionInstanceCustomIndexEXT(q, false)].info.w) +
              rayQueryGetIntersectionPrimitiveIndexEXT(q, false);
    TriInfo ti = triInfo[tri];
    Material m = materials[ti.material];
    if (m.kdLayer.w < 0.0) return true;
    vec2 bc = rayQueryGetIntersectionBarycentricsEXT(q, false);
    vec3 uv1 = vec3(cornerUVs[3 * tri] * (1.0 - bc.x - bc.y) + cornerUVs[3 * tri + 1] * bc.x +
                        cornerUVs[3 * tri + 2] * bc.y, 1.0);
    vec2 uv = vec2(dot(m.baseU.xyz, uv1), dot(m.baseV.xyz, uv1));
    float cone = F.p0.z * rayQueryGetIntersectionTEXT(q, false);
    if (m.flags.w > 0.5) {
        if (collectDecals && decalCount < kMaxDecals) {
            vec4 ink = sampleTexture(m.kdLayer.w, uv, ti.lodBase + log2(max(cone, 1e-7)), m.baseU, m.baseV);
            if (ink.a > 0.01) {
                decals[decalCount] = vec4(ink.rgb * m.kdLayer.rgb, ink.a);
                decalT[decalCount++] = rayQueryGetIntersectionTEXT(q, false);
            }
        }
        return false;
    }
    // Casi sin reducir: en un nivel de mip pequeño el alfa se promedia, y una pieza hecha de trozos (los
    // asientos del coche) desaparecía entera de lejos.
    float lod = textureLodFor(ti.lodBase + log2(max(cone, 1e-7)), vec2(textureSize(textures[nonuniformEXT(int(m.kdLayer.w))], 0)), m.baseU, m.baseV);
    return textureLod(textures[nonuniformEXT(int(m.kdLayer.w))], uv, min(lod, 1.0)).a >= 0.5;
}
#endif
