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
    return sampleTexture(m.kdLayer.w, uv, ti.lodBase + log2(max(cone, 1e-7)), m.baseU, m.baseV).a >= 0.5;
}
#endif
