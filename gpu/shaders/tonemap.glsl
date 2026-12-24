// Curvas de color: de luz (0 a infinito) a lo que sale en pantalla (sRGB, 0 a 1). Se aplican al final de
// todo (bloom.comp): DLSS y el resplandor trabajan con luz de verdad. Si se aplicaran antes, las luces más
// finas que un píxel se promediarían ya recortadas al blanco, y saldrían grises.

vec3 linearToSRGB(vec3 c) { return mix(c * 12.92, 1.055 * pow(max(c, 0.0), vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308))); }

// Al aire libre: la curva ACES, en la aproximación de Krzysztof Narkowicz. Una S como la de la película:
// sombras con contraste, medios tonos con su saturación y luces que se acercan al blanco poco a poco.
vec3 filmic(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }

// Interiores: la de Blender (Filmic, contraste alto), que es con la que se iluminó la escena. Una tabla
// con su valor cada diafragma, de 2^-11 a 2^7, medida renderizando una rampa. Frente a la ACES, los
// negros se quedan negros y las luces pierden el color poco a poco en vez de saturarse.
const float kFilmicTable[19] = float[19](0.0018, 0.0045, 0.0098, 0.0203, 0.0404, 0.0784, 0.1453, 0.2550, 0.4080, 0.5841, 0.7450, 0.8625, 0.9355, 0.9743, 0.9929, 0.9997, 1.0000, 1.0000, 1.0000);
vec3 blenderFilmic(vec3 x) {
    vec3 e = clamp(log2(max(x, 1e-6)) + 11.0, 0.0, 17.999), r;
    for (int c = 0; c < 3; ++c) {
        int i = int(e[c]);
        float f = e[c] - float(i), a = kFilmicTable[max(i - 1, 0)], b = kFilmicTable[i], d = kFilmicTable[i + 1],
              g = kFilmicTable[min(i + 2, 18)];
        r[c] = b + 0.5 * f * (d - a + f * (2.0 * a - 5.0 * b + 4.0 * d - g + f * (3.0 * (b - d) + g - a)));
    }
    return clamp(r * min(x * 4096.0, 1.0), 0.0, 1.0);
}

// AgX (Troy Sobotka, 2022; ajuste de Benjamin Wrensch), la que trae Blender ahora. Al subir la luz, un color no se queda chillón:
// se va aclarando hacia el blanco, como en una foto. Con la ACES una calle a pleno sol parecía un dibujo.
vec3 agx(vec3 x) {
    const mat3 kIn = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336, 0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 kOut = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    vec3 v = clamp((log2(max(kIn * max(x, 0.0), 1e-10)) + 12.47393) / (4.026069 + 12.47393), 0.0, 1.0), v2 = v * v, v4 = v2 * v2;
    v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4 - 6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;
    v = pow(max(v, 0.0), vec3(1.16)); // un punto más de contraste que la neutra
    float l = dot(v, vec3(0.2126, 0.7152, 0.0722));
    return clamp(kOut * (l + (v - l) * 1.14), 0.0, 1.0); // (ya sale en sRGB)
}
// El revelado de la ciudad, medido sobre fotogramas de referencia de Florida a pleno sol: los negros nunca llegan a negro y tiran a
// marrón, los blancos son algo cálidos y los colores, apagados.
vec3 floridaFilm(vec3 x) {
    vec3 c = agx(x);
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = l + (c - l) * mix(0.64, 0.84, smoothstep(0.1, 0.5, l));
    c = mix(c, c * c * (3.0 - 2.0 * c), 0.36); // algo más de contraste en los medios
    c = mix(vec3(0.092, 0.085, 0.073), vec3(0.985, 0.958, 0.912), c);
    return clamp(c, 0.0, 1.0);
}
