// Recorrido de la escena: intersectScene() (TLAS + terreno/mar) y rayos de sombra.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// mask: qué instancias ve el rayo (ver las máscaras en bindings.glsl).
Hit intersectMasked(vec3 ro, vec3 rd, float travelled, uint mask) {
    Hit h;
    h.t = INF;
    h.kind = -3;
    h.emission = vec3(0);
    h.coat = false;
    h.glass = false;
    h.slopeVar = vec2(0);
    h.obj = -1;
    // Primero los objetos y luego el mar, sólo hasta el objeto encontrado: la marcha sobre las
    // olas es cara (hasta 16 evaluaciones de 5 senos) y así se la ahorran los rayos que chocan
    // antes con algo (la plataforma, el coche, una esfera). Para que el recorrido del TLAS no
    // vaya más allá de lo necesario se corta donde el rayo ya está por debajo de todas las
    // olas (y = -A): de ahí en adelante seguro que ha tocado el agua antes.
    float tMax = INF;
#ifndef RT_INTERIOR
    if (isValley()) {
        // El terreno nunca baja de y = 0: por debajo de ese plano seguro que ya lo tocó.
        if (rd.y < -1e-6 && ro.y > 0.0) tMax = -ro.y / rd.y + kEps;
    } else if (rd.y < -1e-6) {
        float tFlat = -ro.y / rd.y, A = kWaveAmp * F.p1.x;
        bool flatSea = A <= 0.0 || travelled + tFlat > kWaterLodDist; // lejos el mar es el plano y = 0
        tMax = (flatSea ? tFlat : (-A - ro.y) / rd.y) + kEps;
    }

#endif

    // Ray query: el hardware recorre el TLAS y los BLAS. Las cajas de las esferas son
    // "candidatas": el shader decide si de verdad hay impacto y en qué t.
#ifdef RT_INTERIOR
    collectDecals = true;
    decalCount = 0;
#endif
    rayQueryEXT q;
    rayQueryInitializeEXT(q, tlas, gl_RayFlagsNoneEXT, mask, ro, kEps, rd, tMax);
    float best = tMax;
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            float t;
            if (proceduralHit(q, t) && t < best) {
                best = t;
                rayQueryGenerateIntersectionEXT(q, t);
            }
        }
#ifdef RT_INTERIOR
        else if (cutoutHit(q)) rayQueryConfirmIntersectionEXT(q);
#endif
    }
#ifdef RT_INTERIOR
    collectDecals = false;
#endif
    bool object = rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
    float tObj = object ? rayQueryGetIntersectionTEXT(q, true) : INF;
    float tw;
#ifdef RT_INTERIOR
    bool water = false;
#else
    bool water = isValley() ? intersectTerrain(ro, rd, tObj, tw) // el prado
                            : intersectWater(ro, rd, tObj, travelled, F.sunTime.w, F.p1.x, tw); // sólo si está antes
#endif
    if (object && !water) {
        h.t = tObj;
        h.obj = rayQueryGetIntersectionInstanceCustomIndexEXT(q, true);
        h.pos = ro + rd * h.t;
        h.objPos = rayQueryGetIntersectionObjectRayOriginEXT(q, true) +
                   rayQueryGetIntersectionObjectRayDirectionEXT(q, true) * h.t;
        mat4x3 M = rayQueryGetIntersectionObjectToWorldEXT(q, true);
        Obj o = objs[h.obj];
        h.kind = int(o.info.x);
        if (h.kind == 0 || h.kind == 3) {
            h.n = normalize(mat3(M) * h.objPos); // esfera unidad: la normal es el propio punto
        } else if (h.kind == 2) {
            h.n = normalize(mat3(M) * boxNormal(h.objPos));
        } else {
            // Triángulo: interpolar las normales y UVs de sus 3 esquinas con las coordenadas
            // baricéntricas que da el hardware.
            int tri = int(o.info.w) + rayQueryGetIntersectionPrimitiveIndexEXT(q, true);
            vec2 bc = rayQueryGetIntersectionBarycentricsEXT(q, true);
            vec3 w = vec3(1.0 - bc.x - bc.y, bc.x, bc.y);
            vec3 nObj = unpackDirection(cornerNormals[3 * tri]) * w.x + unpackDirection(cornerNormals[3 * tri + 1]) * w.y +
                        unpackDirection(cornerNormals[3 * tri + 2]) * w.z;
            if (dot(nObj, nObj) < 1e-12) nObj = vec3(0, 1, 0);
            // Con escala uniforme basta mat3(M); los cristales del valle están estirados (más altos
            // que anchos) y ahí la normal necesita la inversa traspuesta.
            h.n = normalize(o.info.z == 4u ? transpose(inverse(mat3(M))) * nObj : mat3(M) * nObj);
            h.uv = cornerUVs[3 * tri] * w.x + cornerUVs[3 * tri + 1] * w.y + cornerUVs[3 * tri + 2] * w.z;
            vec3 tg = unpackDirection(cornerTangents[3 * tri]) * w.x + unpackDirection(cornerTangents[3 * tri + 1]) * w.y + unpackDirection(cornerTangents[3 * tri + 2]) * w.z;
            h.tangent = vec4(mat3(M) * tg, unpackSign(cornerTangents[3 * tri]));
            h.tri = tri;
            h.scale = length(M[0]);
        }
        h.radius = o.extra.x;
        h.albedo = o.albedoRefl.rgb;
        h.refl = o.albedoRefl.a;
    } else if (water) {
        h.t = tw;
        h.pos = ro + rd * tw;
        h.n = vec3(0, 1, 0);
        h.kind = -1;
        h.refl = 0.1;
        h.albedo = vec3(0);
    }
    return h;
}
Hit intersectScene(vec3 ro, vec3 rd, float travelled) { return intersectMasked(ro, rd, travelled, 0xFFu); }

// Rayo de sombra hasta tMax: basta con el primer impacto. Las bombillas no cuentan.
bool inShadow(vec3 p, vec3 L, float tMax) {
    rayQueryEXT q;
    rayQueryInitializeEXT(q, tlas, gl_RayFlagsTerminateOnFirstHitEXT, kMaskSolid, p, kEps, L, tMax);
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            float t;
            if (proceduralHit(q, t) && t < tMax) rayQueryGenerateIntersectionEXT(q, t);
        }
#ifdef RT_INTERIOR
        else if (cutoutHit(q)) rayQueryConfirmIntersectionEXT(q);
#endif
    }
    return rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Píxel (continuo) donde se veía este punto en el fotograma anterior.
bool previousPixel(Hit h, out vec2 prevPx) {
    vec3 prevWorld = h.pos;
    if (h.kind >= 0) { // objeto que se mueve: el mismo punto con la transformación anterior
        Obj o = objs[h.obj];
        vec4 op = vec4(h.objPos, 1.0);
        prevWorld = vec3(dot(o.prev0, op), dot(o.prev1, op), dot(o.prev2, op));
    }
    return projectDir(prevWorld - F.prevPos.xyz, F.prevFwd.xyz, F.prevRight.xyz, F.prevUp.xyz, F.prevPos.w,
                      F.prevFwd.w, prevPx);
}
