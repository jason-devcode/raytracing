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
