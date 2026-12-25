# Raytracer + DLSS: versión CPU y versión GPU

Dos versiones del mismo mundo (mar con olas, esferas y teteras texturizadas, mundo
infinito, DLSS):

- **Versión 1 — CPU** (`raytracer`, etiqueta `v1-cpu`): todo el trazado de rayos en la
  CPU (SIMD + OpenMP); la GPU sólo hace DLSS.
- **Versión 2 — GPU** (`raytracer_gpu`, carpeta `gpu/`): todo en la GPU con los RT cores
  (Vulkan ray query); DLSS lee directamente las imágenes del shader. Ver más abajo.

Un raytracer escrito a mano en C++ que renderiza en la CPU a baja resolución.
DLSS, ejecutado en la GPU NVIDIA, lo reescala a la resolución de salida.

```
src/math.h          vectores y secuencia de Halton
src/mesh.*          cargador .obj + BVH (SAH) con recorrido escalar y en paquetes SIMD
assets/teapot.obj   la tetera de Utah (Martin Newell), de alecjacobson/common-3d-test-models
assets/redcar/      "Red car" de eubz (OpenGameArt, CC0): .obj + .mtl + texturas .tga
assets/carconcept/  "Car Concept" de Eric Chadwick (Khronos glTF-Sample-Assets, CC-BY 4.0)
src/mesh_gltf.cpp   lector de glTF 2.0 (.gltf/.glb) con cgltf (third_party/cgltf, MIT)
src/textures.h      texturas procedurales de las esferas, filtradas con el ray cone
src/ocean.h         el mar: suma de senos, normales filtradas, seno rápido (escalar y SIMD)
src/simd.h          capa SIMD: el mismo código en escalar, AVX2 (8 carriles) o AVX-512 (16);
                    floats, enteros de 32 bits y máscaras
src/raytracer.*     el raytracer (CPU + OpenMP): color, profundidad, motion vectors, jitter,
                    mundo infinito (rejilla procedural + DDA), niebla, ray cones
src/dlss_bridge.*   Vulkan + NVIDIA NGX: sube buffers, ejecuta DLSS, descarga el resultado
src/main.cpp        ventana SDL2 y modo de prueba sin ventana
third_party/DLSS    DLSS SDK oficial (github.com/NVIDIA/DLSS, v310.9.16)
```

## Compilar

El DLSS SDK de NVIDIA no está en el repositorio (ocupa ~1.4 GB y tiene licencia propia).
Se descarga una vez con:

```bash
./scripts/get_dlss.sh
```

Necesita las cabeceras de Vulkan:

```bash
sudo apt install libvulkan-dev
```

```bash
cmake -S . -B build && cmake --build build -j8
```

Sin `libvulkan-dev` se puede apuntar a otras cabeceras con
`-DVULKAN_HEADERS_DIR=/ruta/a/Vulkan-Headers/include`.

## Ejecutar

```bash
cd build && ./raytracer
```

| Tecla   | Acción |
|---------|--------|
| W A S D | moverse (Shift = correr) |
| Q / E   | bajar / subir |
| Flechas / arrastrar con el ratón | mirar alrededor |
| Espacio | DLSS ↔ reescalado bilineal |
| 1..5    | Ultra Performance, Performance, Balanced, Quality, DLAA |
| − / +   | bajar/subir la salida de DLSS (1080p → 360p); SDL la estira a la ventana |
| J       | jitter on/off (sin jitter, DLSS apenas mejora) |
| P       | pausar la animación |
| O       | solapar CPU y GPU on/off |
| F       | filtrado anisotrópico del tablero on/off |
| K       | paquetes de rayos SIMD on/off |
| M       | mar con olas / suelo de tablero |
| T       | teteras en el mundo infinito: 0 % / 50 % / 100 % de las casillas |
| V       | distancia de visión: 80 / 160 / 320 |
| Esc     | salir |

Modo de prueba sin ventana: guarda `out_dlss.ppm`, `out_bilinear.ppm` y
`out_reference.ppm`, y mide el PSNR frente a una referencia a resolución completa:

```bash
./raytracer --headless [--animate] [--quality 1-5] [--output WxH] [--jitter-sign 1|-1]
            [--obj archivo.obj | --no-obj] [--no-sea] [--no-filter] [--no-packets]
            [--teapots 0..1] [--view-dist D]
```

Para comparar anchos SIMD, compila en otra carpeta forzando el ancho:

```bash
cmake -S . -B build-avx2 -DRT_SIMD=8 && cmake --build build-avx2 -j8   # 1 = escalar, 8 = AVX2, 16 = AVX-512
```

## El mundo infinito

El suelo está dividido en casillas de 3×3. Cada casilla tiene o no una esfera, y su tamaño,
posición, color y material salen de un hash de las coordenadas de la casilla: el mundo no
ocupa memoria y siempre es el mismo. Como cada esfera cabe en su casilla, cada rayo recorre
sólo las casillas que atraviesa, en orden (DDA, como Wolfenstein 3D): la primera esfera que
toca es la más cercana. Una niebla a partir de ~35 unidades oculta el límite de visión (80).
En el centro queda la "plaza" original, con sus esferas animadas (intersección SIMD).

## El mar

El suelo es un mar: `y = H(x, z, t)`, la suma de 5 ondas sinusoidales con direcciones,
frecuencias y velocidades que no guardan proporción entre sí. Por eso nunca se repite y
parece caótico. Todas las esferas flotan: su altura sigue a la ola que tienen debajo, y
sus motion vectors lo tienen en cuenta.

- **Intersección**: el mar siempre está entre `y = ±A` (la suma de amplitudes). Desde
  `y = +A`, el rayo avanza con **pasos seguros**: como la pendiente de las olas está
  acotada, se sabe cuánto se puede avanzar sin cruzar el agua. Así nunca se salta el
  primer cruce, cosa que pasa en rayos rasantes, que pueden cortar varias crestas.
  Si hace falta, se afina con *regula falsi* (variante de Illinois).
- **LOD**: a más de 45 unidades de la cámara, contando todos los rebotes, el mar se trata
  como un plano liso y las olas sólo se notan en las normales.
- **Aspecto**: Fresnel (Schlick), es decir, refleja ~2 % mirando hacia abajo y casi todo en
  ángulo rasante; color más claro en las crestas y algo de espuma; ondas finas que sólo
  afectan a la normal (*normal mapping*), filtradas con el ray cone para que no parpadeen.
- **Seno rápido**: una parábola corregida, con error de 0.001 y sin tablas, así que se
  vectoriza igual que el resto en los paquetes SIMD.

### El mar en la versión GPU

Las 5 ondas de arriba siguen siendo la geometría (mueven los objetos), pero 8 senos parecen gelatina.
Encima va el oleaje fino, por espectro (`gpu/shaders/ocean_waves.comp`, `rt/sea.glsl`):

- **FFT en cada fotograma**: decenas de miles de olas, cada una con la energía que le da el viento
  (k⁻⁴) y su velocidad real (ω² = g·k), sumadas en cuatro mapas de normales animados de 256×256 que
  cubren baldosas de 311, 61, 17 y 4,7 m. El raytracer sólo los lee: el coste no depende de cuántas
  olas haya.
- **Sin patrones**: los lados no guardan proporción, el sitio donde se leen se deforma poco a poco y
  hay rachas de viento. De lejos, las 5 ondas (senos perfectos: un rayado) dejan paso a la capa de
  311 m.
- **Lo que no cabe en un píxel** no se pierde: con cada pendiente se guarda su cuadrado, y al reducir
  la textura la diferencia dice cuánto se inclinan esas olas. De ahí salen los destellos del sol y el
  camino de la luna (Cox y Munk, 1954), que el mar rizado refleje menos que un espejo de refilón
  (Bruneton, 2010) y que lejos refleje una zona de cielo y no un punto (`sea_sky.comp`).
- **Color**: azul marino casi negro, y verde claro donde la luz atraviesa las crestas. No hay
  espuma: con olas de 30 cm un mar de verdad no rompe.
- **Atajos**: el agua profunda no lanza rayo de sombra (apenas se le nota), y donde refleja menos de
  un 4 % usa el cielo ya promediado en vez de un rayo.

![el mar](capturas/gpu_mar.png)

## Mallas .obj (la tetera)

`--obj archivo.obj` carga cualquier malla de triángulos (por defecto `assets/teapot.obj`;
`--no-obj` la quita). Se coloca en el centro de la plaza, con unas 3.2 unidades de ancho,
flotando sobre las olas y girando despacio.

- **Cargador**: vértices `v`, normales `vn` (si no hay, se calculan promediando las caras
  que comparten cada vértice, ponderadas por área) y caras `f` en cualquiera de sus
  formatos (`v`, `v/vt`, `v//vn`, `v/vt/vn`, índices negativos, polígonos de más de 3 lados).
- **BVH con SAH**: un árbol de cajas. Para partir cada nodo se prueban 16 cortes y se elige
  el que minimiza área·triángulos de cada lado. La tetera (6.320 triángulos) queda en
  4.133 nodos y se construye en ~7 ms. Cada rayo visita unas pocas cajas y triángulos.
- **Instancia**: en vez de mover los triángulos, el rayo se pasa al espacio del objeto
  (inversa de posición, giro y escala), así el BVH no se reconstruye nunca. Con la
  dirección sin normalizar, la t es la misma en los dos espacios.
- **Paquetes**: los 16 rayos de un bloque recorren el BVH juntos: se baja a un nodo si su
  caja la toca algún carril activo, y cada triángulo (Möller-Trumbore) se prueba contra
  los 16 rayos a la vez.
- Coste de la tetera en la escena: ~0.5 ms más por fotograma a 427×240.

## Millones de teteras (instanciación)

Cada casilla ocupada del mundo infinito tiene una esfera o, con probabilidad `--teapots`
(0.5 por defecto, tecla T), una tetera. Todas comparten **un único BVH**: cada tetera es
sólo una transformación (posición, tamaño, giro) y un material sacados del hash de su
casilla, así que no ocupan memoria. Tienen textura procedural, flotan, giran a su ritmo y
llevan motion vectors.

Son dos niveles de aceleración, como el hardware de trazado de rayos de las GPU:
- **Nivel superior (TLAS)**: la rejilla con DDA encuentra qué casillas atraviesa el rayo.
  Una esfera envolvente descarta rápido las teteras que el rayo no toca.
- **Nivel inferior (BLAS)**: el BVH de la tetera, en espacio del objeto.
- **En paquetes**: los carriles del bloque que caen en la misma casilla (casi siempre
  varios) se agrupan y recorren juntos el BVH de esa tetera.

Rendimiento (720p Ultra Performance, 427×240, sin ventana; el número de teteras es el que
hay dentro de la distancia de visión):

| Visión | Teteras | Triángulos instanciados | Raytracer | fps (solapando) |
|---|---|---|---|---|
| 80 | 968 | 6 millones | ~12 ms | ~75 |
| 320 | 16.142 | 102 millones | ~13 ms | ~61 |
| 1000 | 157.312 | 1.000 millones | ~75 ms | ~14 |
| 2000 | 627.917 | 4.000 millones | ~68–97 ms | ~10 |

El coste no depende del número de triángulos, sino de cuántas casillas recorre cada rayo.
Por eso ir de 1.000 a 16.000 teteras apenas cuesta, y lo que encarece las distancias
enormes son los rayos rasantes que cruzan cientos de casillas hasta el horizonte.

## Texturas de las esferas

Cada esfera tiene una textura procedural: se calcula con fórmulas, sin imágenes. Con su
semilla (el hash de su casilla) elige uno de seis tipos (franjas, gajos de balón de playa,
tablero, lunares, mármol, planeta gaseoso), dos colores y una orientación propia.
Las esferas espejo alternan zonas de cromo y de pintura según el patrón.

- Las coordenadas se calculan respecto al centro de la esfera, así que la textura va
  pegada a ella al subir y bajar con las olas, y los motion vectors siguen siendo válidos.
- Se **filtran con el ray cone**, como el tablero: las franjas y el tablero usan la
  integral exacta de una onda cuadrada, los lunares un borde suavizado tan ancho como el
  píxel, y el ruido fractal sólo suma las octavas más gruesas que el píxel (el
  "mipmapping" del ruido). Sin esto, las esferas lejanas parpadearían.

## Paquetes de rayos SIMD

Primero el SIMD era "1 rayo contra 16 esferas", pero en el mundo infinito casi todo el tiempo
se va en recorrer casillas. Así que se le da la vuelta: los 16 rayos de un bloque de 4×4
píxeles viajan juntos, cada uno en un carril. Cada rayo sigue su propio camino por la
rejilla (su casilla, su t), pero todos avanzan un paso a la vez con las mismas
instrucciones, y los que terminan se apagan con una máscara (el modelo de las GPU, de
ISPC o de Embree). Funciona porque los rayos de píxeles vecinos recorren casi las mismas
casillas, y los reflejos en el suelo, que es un espejo plano, siguen siendo paralelos.

La imagen es la misma que con el camino escalar: sólo cambian unos pocos píxeles por
redondeo de coma flotante.

Límite actual: con 4 núcleos físicos que comparten la unidad AVX-512 entre sus dos hilos,
el raytracer escala ×2.4 con 8 hilos.

## Lo que hay que darle a DLSS

1. **Color** a resolución de render, tonemapeado a [0,1] (LDR).
2. **Jitter**: cada fotograma el rayo del píxel `(x,y)` pasa por
   `(x+0.5+jx, y+0.5+jy)`, con `jx, jy` de Halton(2,3) − 0.5. A DLSS se le pasa
   **con el signo cambiado** (`-jx, -jy`). Medido aquí: 33 dB de PSNR con el signo
   correcto y 26 dB con el contrario.
3. **Motion vectors** en píxeles de render: `posición_anterior − posición_actual`,
   calculados desde el centro del píxel, sin jitter.
4. **Profundidad** en [0,1], como la de un rasterizador (0 = cerca, 1 = lejos/cielo).

## Cómo se optimizó

| Paso | Qué se hizo | Efecto |
|---|---|---|
| Salida de DLSS en RGBA8 | DLSS escribe en 8 bits: la descarga es un `memcpy` | DLSS + copias: ~40 → ~10 ms |
| Lectura en `HOST_CACHED` | leer memoria de GPU no cacheada desde la CPU es lentísimo | descarga: ~700 → ~16 ms |
| Un solo rayo primario | profundidad y motion vectors salen del mismo impacto | raytracer: ~45 → ~17 ms (con lo de abajo) |
| sRGB por tabla, sin `pow` | `x^64` con 6 multiplicaciones; el sol sólo cerca de su disco | |
| OpenMP | `#pragma omp parallel for schedule(dynamic, 1)` por filas | igual de rápido que un pool a mano, una línea |
| SIMD (esferas en SoA) | un rayo contra 16 esferas por instrucción AVX-512 | raytracer: 19.3 (escalar) → 10.4 (AVX2) → 9.8 ms (AVX-512) |
| Paquetes de rayos | 16 rayos (bloque 4×4) recorren la rejilla juntos, un carril SIMD cada uno; todos los rebotes y sombras | raytracer: 5.8 → 3.3 ms (720p), 28.8 → 15.3 ms (1080p) |
| Hash barato + esfera envolvente | un hash por casilla; la plaza sólo se prueba si el rayo toca su esfera envolvente | |
| Solapar CPU y GPU | `submit()` / `finish()`: la CPU traza N+1 mientras la GPU hace DLSS de N | 52 → 76 fps sin ventana |

## Resultados medidos (RTX 3060 Laptop, i7 Tiger Lake 8 hilos, 1080p Performance)

- Mar + mundo infinito, 720p Ultra Performance (427×240): raytracer ~5 ms, ~150 fps sin
  ventana; en ventana, 120 fps (el vsync de la pantalla).
- Mar + mundo infinito, 1080p Performance (960×540): raytracer ~25 ms, ~34 fps sin ventana.
- Con el suelo de tablero (`--no-sea`): ~3.5 ms y ~17 ms respectivamente.
- DLSS en la GPU: ~9 ms, oculto detrás del raytracer al solapar (1 fotograma de latencia).
- PSNR frente a la referencia de 16 muestras/píxel:
  - escena quieta: bilineal 23.5 dB, DLSS 33.3 dB.
  - escena animada: bilineal 23.4 dB, DLSS 30.2 dB.

---

# Versión 2: raytracer por GPU (`gpu/`)

El mismo mundo, renderizado por completo en la GPU con los RT cores de la RTX:

```bash
cmake -S . -B build && cmake --build build -j8
./build/gpu/raytracer_gpu              # con vsync
./build/gpu/raytracer_gpu --no-vsync   # para medir el rendimiento real
./build/gpu/raytracer_gpu --centro assets/redcar/Red_Car.obj   # otro modelo (.obj o .glb) en el centro
```

Teclas: las mismas que la versión CPU (WASD, Q/E, flechas, ratón, 1–5, −/+, M, T, V, P), y además:
**Espacio** recorre los modos de suavizado (DLSS / nativo / nativo + TAA / nativo + SSAA ×4),
**F1** abre el panel de controles (luz, imagen, calidad, materiales, rendimiento y foto; ver `panel.cpp`), hecho con Dear ImGui. **Tab** cambia de escenario (mar / valle / interior / pabellón / estudio / ciudad), **N** cambia entre día y noche, **G** la iluminación global, **O** la oclusión ambiental (sin G), **B** los mapas de normales del coche, **L** la red de DLSS (K / M / E), **R** ReSTIR para las sombras, **F** 300 farolillos en el mar (muchas luces) y **H** despliega un panel flotante con todos los atajos y el
estado actual de cada opción. El título de la
ventana muestra los tiempos de la GPU (TLAS, rayos, DLSS) medidos con timestamp queries.

Arquitectura (ver [Arquitectura del motor GPU](#arquitectura-del-motor-gpu) más abajo):

```
gpu/src/app/       la ventana: opciones, bucle de fotogramas, panel (F1), atajos (H) y benchmark
gpu/src/edit/      la escena editable: documento con deshacer, archivo .escena y la capa que la dibuja
gpu/src/scenes/    un archivo por escenario, tras una interfaz común (scenario.h), y su registro (scenario.cpp)
gpu/src/city/      la ciudad: plano, moldes, streaming, tráfico y farolas
gpu/src/render/    un fotograma: instancias, descarte, luces, cielo, mar, DLSS, TAA, cámara y resplandor
gpu/src/assets/    mallas, texturas (BC7 con caché), plantas por código y la carga con barra de progreso
gpu/src/gpu/       Vulkan: dispositivo, estructuras de aceleración, pipelines y descriptores
gpu/tests/         pruebas de lo que no necesita la tarjeta (ctest --test-dir build)
gpu/shaders/raytrace.comp   el raytracer: main() e includes de shaders/rt/
gpu/shaders/rt/*.glsl       sus módulos (cámara, escena, valle, óptica, cielo, luces, ReSTIR, GI...)
gpu/shaders/pick.comp       qué objeto hay en un punto de la imagen (un solo rayo)
gpu/shaders/clouds.comp     horneado de las nubes
gpu/shaders/cloud_noise.comp  ruido 3D del que salen sus formas
gpu/shaders/cloud_map.comp    dónde hay nubes y cuánto crecen
gpu/shaders/sea_sky.comp      el reflejo medio del cielo en el mar lejano
gpu/shaders/ocean_waves.comp  el oleaje fino, por FFT
gpu/shaders/bloom.comp        el resplandor de las luces y la curva de color (tonemap.glsl)
gpu/shaders/common.glsl, textures.glsl   mar, tablero y texturas (traducidos de la versión CPU)
```

## Cómo funciona

- **Ray query en un compute shader**: cada hilo es un píxel y hace lo mismo que
  `renderPixel()` de la CPU (jitter, 3 rebotes, sombras, niebla, motion vectors,
  profundidad), pero la búsqueda del objeto más cercano la hacen los RT cores.
- **BLAS**: uno con una caja para la esfera unidad (geometría procedural: el shader calcula
  la intersección exacta) y uno de triángulos para la tetera. Se construyen una vez.
- **TLAS**: se reconstruye cada fotograma con todas las instancias (plaza + mundo infinito
  dentro de la distancia de visión), porque todo se mece con las olas. Es el mismo esquema
  de dos niveles que la rejilla + BVH de la versión CPU, ahora en hardware.
- **El mundo es el mismo**: la escena, la cámara, las olas y los objetos de cada casilla
  vienen del código de la versión CPU (`Scene::at`, `collectGridObjects`). El mar (pasos
  seguros + regula falsi) y las texturas están traducidos a GLSL con las mismas constantes.
- **DLSS sin pasar por la CPU**: el shader escribe color, profundidad y motion vectors en
  imágenes de la GPU; DLSS las lee de ahí y su salida se copia a la swapchain.

## Rendimiento (RTX 3060 Laptop, 1920×1080, sin vsync)

| Modo | Instancias | TLAS | Rayos | DLSS | fps |
|---|---|---|---|---|---|
| DLSS Performance (960×540) | 985 | 0.2 ms | 0.5 ms | ~3.5 ms | ~215 |
| DLSS Performance (960×540) | 16.162 | 0.9 ms | 0.6 ms | ~3.5 ms | ~190 |
| DLSS Ultra Performance (640×360) | 16.162 | 0.9 ms | 0.3 ms | ~2.5 ms | ~240 |
| **Nativo 1920×1080** | 16.162 | 0.9 ms | ~1.8 ms | — | **~320** |

Comparado con la versión CPU (a la que DLSS salvaba: ~15–25 ms de raytracer a 960×540), los
RT cores trazan los rayos en ~0.5 ms. Tanto, que **en esta escena DLSS cuesta más que el
propio ray tracing** y el render nativo a 1080p es más rápido. DLSS compensa cuando cada
rayo es caro (más rebotes, iluminación global, escenas más pesadas), no aquí.

La CPU sigue generando la lista de instancias (~3 ms con 16.000 objetos); con distancias
de visión enormes eso sería el siguiente cuello de botella (se podría generar en un compute
shader).

## Optimización de la versión GPU (escena actual: noche, 7 luces, coche de 213k triángulos)

`./build/gpu/raytracer_gpu --bench [carpeta]` mide sin vsync 12 vistas fijas (plataforma,
coche de cerca, mar de día, farolillos, día, techos, techos de noche, caseta, valle, valle de
noche, valle a ras de suelo y cristales; `--vista nombre` para una sola) con la animación determinista, en DLSS Performance y en nativo
1080p, y guarda una imagen de cada vista para comprobar que una optimización no cambia el
resultado. Cada cambio se midió 3 veces (el ruido entre ejecuciones es de ±5–10 %).

Lo primero fue ver **dónde se va el tiempo**, quitando cada parte una a una (vista del
coche, nativo 1080p, 12.1 ms de rayos): los rayos de sombra de las 7 luces puntuales,
~5.7 ms; los rebotes 2 y 3, ~4.4 ms; la oclusión ambiental, ~2.6 ms; la sombra de la luna,
~0.6 ms; el reflejo del cristal, ~0.1 ms. Lo que funcionó:

| Cambio | Efecto | Imagen |
|---|---|---|
| DLSS con la red **K** en vez de la que elige el SDK en modo Performance (M) | 3.4 → 1.9 ms | otra red (tecla L) |
| No lanzar el rayo de sombra de una luz cuyo aporte no cambiaría el píxel (< 0.2 niveles de 255) | −10 % en rayos | idéntica |
| La plataforma y los postes como 12 triángulos en vez de caja procedural: el hardware no tiene que volver al shader en cada candidato | −8 % en rayos | idéntica |
| La oclusión ambiental sólo donde se notaría | ~0 | idéntica |

Lo que se probó y **no** mejoró nada (y se descartó o se dejó por neutro): recorrer los
objetos antes que el mar, otros tamaños de grupo (8×4, 16×8, 4×8), `spirv-opt -O`, el TLAS
construido para trazar rápido en vez de para construirse rápido, y una sola luz al azar en
los reflejos (−0.6 ms pero con ruido visible en nativo).

| Vista | Antes (rayos + DLSS) | Después | |
|---|---|---|---|
| Plataforma, DLSS-P | 2.66 + 3.60 = 6.25 ms | 1.97 + 1.91 = 3.88 ms | −38 % |
| Coche, DLSS-P | 3.62 + 3.49 = 7.11 ms | 2.96 + 1.93 = 4.89 ms | −31 % |
| Mar de día, DLSS-P | 1.19 + 3.64 = 4.83 ms | 1.11 + 2.07 = 3.18 ms | −34 % |
| Coche, nativo 1080p | 12.01 ms | 9.98 ms | −17 % |

"Imagen idéntica" quiere decir dentro de lo que ya varía entre dos ejecuciones iguales: el
render no es determinista al 100 % (un 0.01 % de los píxeles cambia de una ejecución a otra,
por empates en el recorrido del BVH, que se reconstruye cada vez).

Lo que queda es casi todo rayos de sombra del primer impacto (7 por píxel, casi todos sin
obstáculo, así que recorren el TLAS entero). Bajar de ahí ya pasa por técnicas estadísticas
(muestrear pocas luces por píxel y reutilizar entre píxeles y fotogramas, tipo ReSTIR) que
cambian la imagen por ruido que luego hay que limpiar.

## ReSTIR para las sombras (tecla R, activo por defecto)

Con la iluminación exacta, el primer impacto de cada píxel lanza un rayo de sombra por luz
(7). ReSTIR DI (*Reservoir-based Spatio-Temporal Importance Resampling*, Bitterli et al. 2020)
lanza **uno**:

1. **Candidatos**: se sortea una luz con probabilidad proporcional a lo que aporta sin sombra
   (p̂, sólo cuentas, sin rayos). Con el peso W = Σp̂ / p̂(elegida), en promedio sale la suma
   de todas.
2. **Reuso**: el "reservorio" (luz elegida, W, y M = cuántas muestras resume) se combina con
   el de ese mismo punto en el fotograma anterior (reproyectado con el movimiento) y con los
   de 4 vecinos, si su superficie se parece (normal y distancia). Los reservorios del
   fotograma anterior están ya terminados, así que todo cabe en el mismo pase. M se limita a 20.
3. **Visibilidad**: sólo la luz elegida lanza su rayo.

Con un solo sorteo, la primera versión tenía **ruido de color en toda la imagen**: las luces
son de colores distintos (farolas naranjas, farolillos cian, magenta, verde) y elegir una
por píxel hace que el color baile aunque todas se vean. La solución es una **variable de
control**: la luz sin sombra de todas se calcula exacta y ReSTIR sólo estima la parte que
tapa la sombra, que se resta. Donde todas las luces se ven, la imagen es idéntica a la
exacta; el ruido queda sólo dentro de las sombras. Para que el reuso ayude justo ahí, los
reservorios se guardan con W = 0 si su luz se veía: sólo se propagan luces *tapadas*, y en
una sombra los píxeles aprenden qué luz la proyecta.

**Con las 7 luces de la plataforma no compensa**: los rayos de sombra del primer impacto son
una parte pequeña del total y ReSTIR añade su propio trabajo (en nativo: −5 a −12 % en la
plataforma, −2 % en el coche, +12 % mirando al mar de día). Aun así viene **activo por
defecto**; `--sin-restir` (o la tecla R) vuelve a las sombras exactas, con un rayo por luz.
El supermuestreo x4 usa siempre las exactas.

### Con muchas luces: 300 farolillos (tecla F)

La tecla **F** (o `--farolillos N`, hasta 1000) pone farolillos de papel flotando en el mar
alrededor de la plataforma, cada uno con su luz cálida (alcance 6) que se refleja en el agua,
el coche y las esferas.

![farolillos](capturas/gpu_farolillos.png)

Para que esto funcione hicieron falta tres cosas:

- **Las luces en un buffer** (hasta 1024) en vez del uniform (16).
- **Una rejilla de luces**: con 307 luces, lo caro no eran los rayos sino recorrer las 307 en
  cada impacto aunque a cada punto sólo lleguen unas 20. La CPU reparte en cada fotograma las
  luces en celdas de 4×4 del plano según su alcance, y cada punto sólo mira las de su celda.
  Sólo esto bajó el modo exacto de ~23 a ~12 ms en nativo.
- **ReSTIR también en los reflejos** (un rayo, sin reuso): si no, con 20 luces por punto, los
  rebotes lo dominarían todo.

Y ajustes de ReSTIR que salieron de comparar con la imagen exacta:

- En el primer impacto, ReSTIR estima **qué fracción de la luz llega** (p̂(y)·W·visible / Σp̂) y
  la aplica a la suma exacta de todas: sin ruido de color, y 1 donde todo se ve. Los
  reservorios se guardan con W = 0 si su luz estaba tapada, como en el ReSTIR original, así
  que se reusan sobre todo las luces que se ven. En los reflejos, sin reuso, se resta lo que
  tapa la sombra (sin sesgo).
- **Reuso espacial pequeño**: con 4 vecinos a 12 píxeles, la sombra fina de un poste
  desaparecía (los vecinos iluminados la "borraban": es el sesgo de no comprobar la
  visibilidad de las muestras ajenas desde cada píxel). Con 2 vecinos a 4 píxeles más el
  fotograma anterior se conserva, con algo menos de reducción de ruido.
- La fracción no se recorta a 1: recortar sólo por arriba oscurecía la imagen en promedio.

Resultado (vista de los farolillos, rayos):

| | Exacto (1 rayo por luz) | ReSTIR (1 rayo) | |
|---|---|---|---|
| DLSS Performance (960×540) | 3.49 ms | 2.38 ms | −32 % |
| Nativo 1080p | 11.5 ms | 8.2 ms | −29 % |

En un fotograma suelto en nativo queda algo de ruido dentro de las sombras (PSNR 32 dB
frente a la exacta, −1.7 niveles de media); con DLSS o TAA se promedia entre fotogramas.
Izquierda exacto, derecha ReSTIR:

![exacto y ReSTIR](capturas/gpu_restir_comparacion.png)

## Escenarios (tecla Tab)

Un número de escenario va de la CPU al shader (en el uniform) y cambia el suelo, los objetos,
las luces y la plataforma del coche. `--escenario valle` arranca en el segundo `--escenario garaje` en el tercero y
`--escenario pabellon` en el cuarto, `--escenario estudio` en el quinto y `--escenario ciudad` en el sexto.

- **0, el mar**: lo de siempre, la plataforma de mosaico con pérgolas y caseta entre las
  esferas y teteras del mundo infinito.
- **1, el valle**, al estilo "Frutiger Aero" (la estética de los fondos de escritorio de
  mediados de los 2000): prado verde, cielo azul con nubes y cosas de cristal brillante.

![el valle](capturas/gpu_valle.png)
![el valle de noche](capturas/gpu_valle_noche.png)

### El valle

- **Terreno**: un campo de alturas, llano en el centro y con lomas suaves (de 2 a 8) alrededor, que se traza
  como el mar: con pasos seguros (en cada paso se avanza lo que falta para tocarlo dividido
  por lo rápido que puede acercarse, según la pendiente máxima), así que nunca se lo salta. La
  misma fórmula está en la CPU, para posar encima los cristales y el pasto.
- **Césped de verdad**, hasta el horizonte: una malla de 1×1 m con 1500 briznas cortas (6–14 cm,
  cada una un triángulo afilado, con altura, grosor e inclinación al azar; 3 parches distintos
  para que no se repita el patrón) que se instancia en dos anillos alrededor de la cámara:
  parches de 1 m hasta 40 m y de 2 m hasta 130 m. De 90 a 130 m las briznas se acortan hasta
  fundirse con el suelo, que ahí tiene el color medio del césped y su misma variación (cada
  brizna ya ocupa menos de un píxel); más allá, hasta el horizonte, el prado es esa textura,
  con grano y relieve de matas: grano a varias escalas (filtrado hasta lo que cabe en un
  píxel, y estirado para que tenga el contraste de un prado real, que mezcla huecos oscuros y
  puntas al sol) y un relieve barato, comparando el ruido en el punto y un poco más hacia el
  sol para oscurecer el lado de cada mata que no lo mira. Sin eso, la textura filtrada se
  volvía un verde liso y las colinas se veían planas. Cada parche va girado al azar y cizallado para seguir la pendiente. Las briznas
  van de un verde medio en la base a verde amarillento en la punta, con poca variación, y su
  normal está muy inclinada hacia arriba: un césped denso recibe la luz como una alfombra, no
  como láminas sueltas. Reciben la sombra del coche. Debajo, una textura del mismo verde
  rellena lo que asoma entre ellas. (La primera versión, con briznas largas, bases casi negras
  y alguna seca, parecía maleza más que césped.)

  Detalles que hacían que no pareciera real, y cómo se resolvieron:
  - **Calvas que se repetían**: cada parche se giraba un ángulo cualquiera, y un cuadrado
    girado no cubre las esquinas de su celda. Ahora sólo se gira 0, 90, 180 o 270° (y a veces
    en espejo: 8 variantes), y las briznas van en una rejilla con un desplazamiento al azar
    dentro de cada celda, en vez de del todo al azar (que deja grumos y huecos).
  - **Zonas cuadradas**: había anillos con parches de 3 y 9 m. Cada parche sigue la pendiente
    con un plano, y el error de ese plano crece con el cuadrado de su tamaño: en uno de 9 m,
    hasta ~40 cm, así que se veían escalones en los bordes, además de briznas 9 veces más
    anchas que las de al lado. Ahora los parches son de 1 y 2 m (error de milímetros).
  - **Arcos sin pasto** en el borde entre anillos: un parche grande con el centro justo antes
    del comienzo de su anillo se descartaba y los pequeños del anillo interior no llegaban. Cada
    anillo empieza ahora un poco antes. Comprobado con una simulación de la cobertura: antes
    quedaba sin pasto el 0.4–0.8 % del prado, ahora nada.
  - **Verde lima plano**: el color varía a gran escala con ruido según la posición (zonas más
    claras, más oscuras y algo amarillentas), que además disimula la repetición; el suelo que
    asoma entre briznas es más oscuro que ellas (es su base, en sombra) y las briznas casi no
    tienen brillo especular (con la normal hacia arriba, las puntas brillaban blancas al sol).
  - **Burbujas de arcoíris**: una pompa de jabón es casi del todo transparente; su color de
    película fina está en lo que refleja, sobre todo en los bordes. Ahora son así, y hay menos
    y más pequeñas.
  Con DLSS Performance, el valle cuesta unos 4.5–5 ms de rayos.
- **Cristales y burbujas con óptica de verdad** (ver abajo): cristales de cuarzo (prismas
  hexagonales con punta) en racimos por las laderas, 55 burbujas de jabón de todos los tamaños
  a todas las alturas (más abajo que arriba), y "cristal líquido": 46 gotas macizas de vidrio
  de colores (magenta, cian, naranja, azul, violeta), en racimos junto a la plataforma y
  flotando alrededor.
- **Plataforma** blanca brillante con un cristal de cuarzo en cada esquina; de noche, orbes de luz
  flotando alrededor.
- **Visión nocturna** (en los dos escenarios): con poca luz el ojo pierde los colores, así
  que de noche lo poco iluminado se desatura hacia un gris azulado; lo que está bajo una luz
  conserva su color. Sin esto, el prado a la luz de la luna se veía verde chillón.
- La bruma del valle llega mucho más lejos (260 en vez de 80) y el terreno no proyecta sombras
  (las colinas no tapan el sol: sólo los objetos lo hacen).

![briznas de pasto de cerca](capturas/gpu_valle_pasto.png)

### El garaje: escenas de interior hechas en Blender

El tercer escenario es una escena de Blender entera: un garaje con un Bugatti, 918.000
triángulos, 20 tubos fluorescentes y el suelo mojado. No va en el repositorio (el modelo no es
nuestro); si falta, el programa funciona igual y Tab sólo cambia entre el mar y el valle.

**Exportar una escena** (Blender 4.0, sin ventana), la que sea:

```bash
blender -b escena.blend --python gpu/tools/export_blend.py -- assets/garaje/garaje.glb --texturas carpeta/ --suelo "wet road.001" 4096
```

Escribe el `.glb` (geometría con los modificadores aplicados y materiales PBR) y un `.luces` (de
texto: las luces y la cámara). `--texturas` es donde buscar las que falten, `--max-tex N` limita
su tamaño (1024) y `--suelo` hornea con Cycles una superficie plana cuyo material sea
procedural (aquí, los charcos). Con otra ruta: `raytracer_gpu --interior otra.glb`.

Qué se pierde: las mezclas procedurales sin hornear se quedan en una textura o un color medio;
el relieve ("bump") se ignora salvo en el suelo horneado, que tampoco lo lleva; no hay
animaciones, partículas, volúmenes ni cielo HDRI. Una escena abierta se vería con el fondo negro.
Si es grande, conviene ponerle un tope de memoria
(`systemd-run --user --scope -p MemoryMax=5G blender ...`).

**Cómo se ilumina** (`shaders/rt/interior.glsl`). Todo lo que emite es un cilindro: un tubo lo es
de verdad; una bombilla, uno muy corto; un panel, uno que sólo emite hacia un lado.

- *Luz difusa*: la integral de una línea que emite tiene fórmula exacta. Se elige una luz al
  azar (con un peso barato, la potencia entre la distancia al cuadrado), se evalúa la fórmula con
  esa y un rayo de sombra dice si llega. Se acumula hasta 32 fotogramas con el rebote (GI).
- *Reflejo en algo rugoso*: qué parte del lóbulo de GGX tapa el tubo. En coordenadas angulares el
  tubo es una franja recta y la integral también tiene fórmula. El lóbulo es más estrecho a los
  lados que en vertical cuando se mira de refilón: de ahí las estelas del suelo mojado. Con una
  gaussiana en vez de GGX salían cortes negros: las colas largas se ven con luces tan brillantes.
- *Espejos* (rugosidad < 0,08): el rayo reflejado ve la luz directamente.
- *Recorte por alfa* (grafitis, rejillas): esos triángulos van en un BLAS no opaco y el shader
  decide en cada impacto, también en las sombras.

**Comparado con Cycles.** Para afinarlo se renderizaron las mismas vistas en Blender (64 muestras, unos
30 s cada una) y se fue igualando lo que no coincidía:

- *La curva de color* es la de Blender (Filmic, contraste alto), medida renderizando una rampa
  (`tonemap.glsl`). La ACES de los otros escenarios levantaba los negros y teñía las luces de cian.
- *Las luces sin malla* (el panel de 3×3 m y el foco) se ven en los espejos (`lampsSeen`): sin su reflejo
  la pintura del coche parecía plástico gris.
- *Grafitis*: tinta más o menos transparente mezclada con la pared que hay detrás. El rayo los atraviesa y
  los apunta por el camino; recortados al 50 % salían a mordiscos.
- *Suelo*: filtro anisótropo (de refilón se veía borroso), y la rugosidad horneada como emisión: el
  horneado "ROUGHNESS" de Cycles la mezcla con la del difuso y se queda corto.

Quedan diferencias: los asientos rojos no se ven tras el cristal, algunas pegatinas tienen un borde claro
y la lámpara naranja es más plana.

Tiempo (`--bench`, 1080p DLSS Performance, RTX 3060 Laptop): unos 8,5 ms de GPU por fotograma.

### El pabellón: un modelo suelto en un parque al atardecer

El cuarto escenario parte de un modelo descargado que no se incluye: hay que dejarlo en
`assets/pabellon/pabellon.glb` (o usar `--pabellon otro.glb`). Es una sola malla de casi 2 millones de triángulos con
un material, sin cristales ni luces; está hecha de una pieza, y de cerca los muebles se ven fundidos.
Lo demás se pone por código (`scenario_pavilion.cpp`), colocado a medida de ese edificio:

- *Vidrios* en los ventanales y la barandilla, cada uno girado una pizca: así se quiebra el reflejo.
- *Luces*: lámparas colgadas, balizas, focos de jardín y el fuego, que es un volumen que se recorre
  dentro de una esfera (`flame()` en `optics.glsl`) y alumbra temblando.
- *Plantas* (`foliage.cpp`): árboles que se ramifican, arbustos, gramíneas y rocas. Una hoja a
  contraluz no está en sombra: deja pasar el sol, y sale verde amarillenta.
- *Atardecer* (`sunset()` del escenario): cielo, nubes y luz ambiente propios. El sol se toma como un disco
  y no un punto, para que la luz entre las hojas no tenga bordes duros. Con **N**, de noche.

Tiempo (`--bench --vista pabellon`, 1080p DLSS Performance, RTX 3060 Laptop): de 9,7 a 10,8 ms de GPU.

### El estudio y su jardín: objetos escaneados

El quinto escenario busca el mayor realismo posible con objetos de verdad, escaneados a partir de fotos por
[Poly Haven](https://polyhaven.com) (CC0). No se incluyen; se descargan y se montan con tres órdenes (unos
900 MB, y hace falta Blender 4.0):

```
python3 gpu/tools/estudio_descarga.py assets/estudio/fuente
blender -b --python gpu/tools/estudio_monta.py -- assets/estudio/fuente assets/estudio/estudio.blend
blender -b assets/estudio/estudio.blend --python gpu/tools/export_blend.py -- assets/estudio/estudio.glb --max-tex 2048
```

- *Lo modelado por código* (`estudio_monta.py`): la habitación con sus molduras, la puerta, las cortinas, la
  librería, la alfombra, la casa por fuera, el terreno y dónde va cada planta.
- *Dentro y fuera* (`interior.glsl`): en la habitación ilumina el sol que entra y la luz de cielo de las
  ventanas, como paneles; fuera, nuestro cielo con nubes. La exposición se adapta al salir, como el ojo.
- *Copias*: cada planta o parche de césped es un molde con miles de instancias (el fichero `.copias`). Hay cientos
  de millones de triángulos a la vista y unos 8 en la memoria.
- *Memoria*: texturas en BC7 (`bc7.h`; la primera carga las comprime y las guarda en `~/.cache/raytracer-dlss`),
  normales en 32 bits y BLAS compactados. Sólo hay un escenario grande a la vez en la tarjeta.

### La ciudad: calles que se generan solas

El sexto escenario es una ciudad costera inventada, al estilo de Miami, de unos 9 × 30 km. No hay nada colocado a mano: de una
semilla salen las avenidas, los barrios, los solares y cada cosa que hay en ellos. En el panel (F1 → Ciudad) se cambian la semilla,
la vegetación, el mobiliario, la altura de los centros, el tráfico y lo mojado que está el suelo.

Los modelos no van en el repositorio (`assets/ciudad/` está en `.gitignore`):

```bash
python3 gpu/tools/ciudad_descarga.py assets/ciudad      # Poly Haven, CC0: mobiliario y materiales, unos 1000 MB
python3 gpu/tools/modelos_descarga.py                   # 52 edificios, árboles y objetos, Creative Commons, unos 560 MB
python3 gpu/tools/coches_descarga.py                    # 23 vehículos y 4 palmeras, Creative Commons, unos 390 MB
blender -b -P gpu/tools/coches_prepara.py -- assets/ciudad/coches
blender -b -P gpu/tools/verde_prepara.py -- assets      # usa también las plantas del estudio
blender -b -P gpu/tools/modelos_prepara.py -- assets/ciudad
```

Los modelos son de sus autores (la lista, con la licencia de cada uno, está en `coches_descarga.py` y `modelos_descarga.py`; algunos
son de uso no comercial). Donde falta uno se usa el que se modela por código.

- *Moldes* (`city_moulds.cpp`): unos 280, casi cinco millones de triángulos, entre reales y hechos por código. Los edificios se modelan al entrar (hoteles déco, pisos,
  torres, rascacielos, locales y casas), con sus bajantes, aires acondicionados, escaleras de incendios, rejillas y contadores.
- *Reglas* (`city_layout.cpp`): "un banco cada 27 m, a metro y pico del bordillo, de espaldas a la calle, si cabe". El orden de la
  tabla es la prioridad: lo primero ocupa su sitio y lo demás se adapta. Cada barrio tiene las suyas.
- *Barrios*: hoteles déco en la costa, torres, centro, calles mixtas con solares, y casas en parcela con su césped, entrada de coche,
  vallas, arbolado, cubos, buzón y tendido eléctrico. Los cruces pequeños llevan stop en vez de semáforo.
- *Streaming* (`city_stream.cpp`): cada manzana se genera en otro hilo al acercarse y se tira al alejarse. A menos de 230 m lleva todo
  el detalle; más allá, sólo suelo, edificios, farolas y árboles. Volando a 45 m/s el peor fotograma medido es de 27 ms.
- *Tráfico* (`city_traffic.cpp`): cada coche mira al de delante (modelo IDM) y al semáforo, y en los cruces sigue o tuerce.
- *Superficies* (`rt/city.glsl`): las texturas se cortan en hexágonos puestos al azar, así que ningún metro se repite; su mapa de
  altura se recorre con el rayo (parallax occlusion) y da oclusión y sombra propia. Las habitaciones tras las ventanas son una caja
  que sólo existe en el shader.
- *Luces* (`city_lights.cpp`): de noche hay cientos de farolas; una rejilla apunta las nueve que más iluminan cada celda de 16 m.
- *Luz*: el rebote se traza, y lo que choca cerca recibe menos cielo: así oscurecen los rincones, los aleros y los bajos de los coches. Lo
  acumulado en el tiempo pierde el detalle, y se lo devuelve la normal del relieve al pintar.
- *Chapa*: pigmento metalizado bajo un barniz que refleja, con el destello del sol en los dos.
- *Color* (`floridaFilm` en `tonemap.glsl`): AgX con un revelado ajustado midiendo fotogramas de referencia: negros levantados y cálidos, colores
  apagados. La ACES, con tanto sol, daba un aspecto de dibujo.
- *Cámara* (`camera_pass.cpp`, `camera.comp`): entre el DLSS y el revelado, sobre la luz sin recortar (HDR). Mide la escena como un
  fotómetro y adapta la exposición con retraso, como el ojo; abre un poco las sombras y sujeta el cielo por zonas, sin halos; añade rayos
  de sol muy suaves, nitidez que respeta los bordes y algo de grano. A contraluz, la bruma se dora hacia el sol. Todo se regula en el
  panel (F1), y en los demás escenarios se activa con «Cámara HDR». La salida sigue siendo SDR: el efecto está en la imagen, no en la pantalla.

**Impostores, medidos antes de hacerlos.** La idea era cambiar los árboles lejanos por fotos desde muchos ángulos. Quitando del todo la
vegetación a más de 60 m se ahorran 0 ms a pie de calle y unos 2,5 ms desde el aire de noche: ése es el tope de lo que podrían dar. Al
trazar rayos, un modelo repetido cuesta casi lo mismo lejos que cerca, así que se quedan los modelos de verdad.

| Vista (DLSS Performance, 1080p) | rayos | total |
|---|---|---|
| Paseo marítimo | 10,4 ms | 13,9 ms |
| Calle de casas | 10,6 ms | 14,2 ms |
| Barrio desde el aire | 14,6 ms | 18,0 ms |
| Calle con coches de cerca | 14,0 ms | 17,3 ms |
| Calle de noche | 17,7 ms | 20,9 ms |

La primera vez que se entra, el controlador tarda más de medio minuto en compilar el shader; el resultado se guarda en
`~/.cache/raytracer-dlss` y las siguientes son unos 20 s de carga.

### El plano de materiales: texturas que se calculan donde da el rayo

`--escenario plano` es un suelo infinito para comparar tres asfaltos (en el panel, o con `--material foto|procedural|mezcla|tres`):

- *De foto*: el escaneado que usa la ciudad, con su relieve.
- *Calculado* (`shaders/rt/asphalt.glsl`): ninguna textura, sólo una semilla. No es ruido con color, sino el asfalto construido como el de
  verdad: áridos de tres tamaños (Voronoi con pesos) medio hundidos en betún, que el tráfico deja desnudos y pulidos por arriba; huecos
  donde han saltado; grietas; polvo en lo hondo; aceite y gravilla suelta. El rayo baja por ese relieve, que hace sus propias sombras.
- *Mezcla*: la foto, con las manchas y grietas de cada sitio por encima de su tamaño y el grano fino por debajo.

Cada detalle se apaga al acercarse al tamaño del píxel y deja su media, que es lo que hacen los mipmaps; sin eso, de lejos hierve.

Al acercarse, el detalle crece sin un último nivel (`closeUp()`): capas cada vez más finas, cada una a menos de la mitad de la anterior, hasta
llegar al tamaño del píxel. Rugosidad, cristales del mineral (soldados: se distinguen por el tono, no por surcos), arena y poros en el
betún. Cada capa entra poco a poco. En la mezcla, además, la foto se lee por un sitio un poco torcido y se le devuelve contraste, para
que los contornos de las piedras no se deshagan al ampliarla.

**Sin repetición** (`shaders/rt/aperiodic.glsl`). La mezcla reparte la foto sobre un mosaico de Penrose, que por mucho que se extienda nunca
coincide consigo mismo. No se guarda: donde da el rayo se baja desde un triángulo de casi 2 km hasta uno de medio metro, en 17 divisiones, con
las esquinas en enteros exactos. Cada esquina lleva un recorte con su giro y su sitio al azar, y se funden los tres del triángulo. El mosaico
solo no bastaba: la foto trae varias grietas casi paralelas, y algo que se reconoce delata la copia se ponga como se ponga. Los recortes
salen de una franja sin grietas, y las grietas las pone el cálculo. En el panel, «Ver el mosaico» lo enseña (`--material mosaico`). Más allá
de unos 1,8 km del centro el mosaico se acaba.

**Volumen** (`shaders/rt/ground_volume.glsl`). Piedras y grietas son un solo relieve en metros, y el rayo baja por él hasta chocar (relief
mapping). La sombra y el cielo que se ve salen de mirar en ese mismo relieve. Las grietas tienen paredes y fondo, se abren y se cierran, se
desconchan, y su borde sigue a las piedras. En la mezcla, de lejos las piedras son las de la foto; de cerca, donde ya no tiene bordes, son
calculadas y cada una toma el color que tiene la foto en su centro.

**El suelo se calcula una vez y se guarda un rato** (`render/ground_cache.*`, `shaders/ground_bake.comp`). Un mapa de alturas de lo que se está
viendo, en nueve niveles de 0,04 mm a 1 cm por punto, que siguen a la cámara: como las texturas virtuales, pero lo que falta no se lee del
disco, se calcula, unas 96 baldosas por fotograma como mucho. Ocupa unos 75 MB, se ande lo que se ande. Con eso el rayo lee en vez de calcular
y puede dar muchos pasos: el choque es exacto (con pocos se veían capas al ampliar) y hasta el grano de décimas de milímetro da sombra y
tapa luz. El detalle más fino se evalúa en 3D, para que en las paredes no se estire en rayas.

| Rayos, 1080p DLSS Performance | quieto | andando a 0,8 m/s |
|---|---|---|
| De pie | 7,4 ms | 7,3 ms |
| A 60 cm del suelo | 9,7 ms | 11,3 ms |
| Muy ampliado con el zoom | 10,1 ms | 11,4 ms |

La foto sola cuesta entre 0,5 y 1 ms. Calcular el relieve en cada paso, sin guardarlo, costaba 32 ms. Para medir: `--material`, `--plano
desgaste grietas suciedad relieve` y `--andar v`, que hace avanzar la cámara del benchmark.

### El reloj: un día entero

Con el reloj (en el panel, **F1**; **C** lo pone en marcha) el sol, la luna, el cielo y las luces son los de cada
hora. En el estudio va de fábrica; en los demás escenarios al aire libre se activa en el panel.

- *La atmósfera* (`atmosphere.*`) se calcula con física: dispersión de Rayleigh y de Mie, absorción del ozono y
  rebotes múltiples (Bruneton 2008, Hillaire 2020). El cielo de una hora es una imagen de 128x96 que tarda unos
  milisegundos en la CPU. De ella salen también el color del sol y la luz ambiente. El horizonte claro, los colores
  del ocaso y la sombra de la Tierra en el crepúsculo no están pintados: salen solos.
- *El sol* mide medio grado, como el de verdad, con el borde más oscuro; lo que lo agranda es el resplandor.
- *La luna* es una bola iluminada por el sol, así que su fase sale sola. Las estrellas giran alrededor de la polar.
- *Las nubes* se hornean seguidas mientras el sol se mueve y, entre tanto, se corrige su color (`SkyBaker::tint`).
- *De noche* se encienden las luces de cada escenario; en el estudio, la lámpara, el farol y las guirnaldas.
- La luz real baja miles de veces entre el mediodía y el crepúsculo; aquí se comprime, como hace el ojo al adaptarse.

### Óptica: cristales de cuarzo y burbujas de jabón

Antes eran una lámina fina: el rayo los atravesaba recto y se teñía. Ahora:

- **Cristal sólido** (cuarzo, índice de refracción 1.54):
  - **Refracción** con la ley de Snell al entrar y al salir: a través del cristal el fondo se
    ve desplazado y deformado (en la punta, el coche aparece del revés).
  - **Fresnel exacto** de un dieléctrico (polarizaciones s y p) para cuánto se refleja y cuánto
    pasa; el reflejo exterior es un rayo aparte.
  - **Reflexión interna total**: desde dentro, con mucha inclinación, la luz no sale y rebota:
    los destellos de las aristas.
  - **Absorción de Beer-Lambert**: lo que atraviesa d unidades se queda en exp(-σ·d) por
    canal, y σ absorbe sobre todo el rojo. El color aguamarina sale del grosor recorrido (más
    intenso donde es grueso, casi transparente en los bordes finos), no de un tinte fijo.
  - La forma, un prisma hexagonal con punta (malla generada), estirado en cada instancia; con
    escala no uniforme la normal se transforma con la inversa traspuesta.
- **Burbuja de jabón**: una película de agua (índice 1.33) de unos cientos de nanómetros. La
  luz se refleja en sus dos caras y las dos ondas se suman o se anulan según la diferencia de
  camino, que depende del grosor, del ángulo y de la longitud de onda: **interferencia de
  película fina** (fórmula de Airy), calculada por canal a 650, 532 y 450 nm. El grosor es
  menor arriba (el agua escurre hacia abajo) y tiene remolinos que se mueven, así que salen las
  franjas de color de una pompa real; donde es finísima no refleja nada. Por ser tan fina no
  desvía la luz: lo que no refleja sigue recto.
- **Gotas de vidrio de colores**: vidrio macizo (índice 1.5) como el cuarzo, pero cada una con
  su absorción: la magenta absorbe el verde, la cian el rojo, la naranja el azul... Por
  Beer-Lambert, intensas en el centro (más vidrio que atravesar) y casi transparentes en el
  borde. En una esfera la salida se calcula directamente (la cuerda mide 2·r·cos θ y no puede
  haber reflexión interna total), sin volver a recorrer la escena; lo mismo con la cara de
  atrás de las burbujas.
- Los reflejos débiles de un vidrio (de frente refleja ~4 %) toman el color del cielo sin
  nubes en vez de trazar un rayo: es casi lo único que se distingue en ellos. Los fuertes (en
  los bordes) se trazan.
- Atravesar cristales no cuenta como rebote (hasta 12 pasos por camino).
- Con DLSS, el valle con todo esto cuesta unos 6–7 ms de rayos (~105–115 fps); las gotas son
  lo más caro (~2 ms).

![cristales y burbujas](capturas/gpu_cristales.png)

## Zonas techadas y luces de interior

La plataforma mide ahora 16×16 (el mundo infinito deja libre un círculo de radio 13) y, alrededor
del coche, tiene tres zonas con techo para ver cómo se iluminan los rincones a la sombra:

- **Pérgola noroeste**: techo de madera sobre 4 columnas, con una **lámpara colgante**.
- **Pérgola noreste**: igual, **sin luz**: bajo el techo sólo llega la luz ambiente (y la
  oclusión ambiental la oscurece aún más junto a las columnas).
- **Caseta sur**: paredes por tres lados y techo, abierta hacia el centro, con una **lámpara
  dentro**: se ve cómo la luz cae con la distancia por las paredes y el techo y cómo queda el
  rincón del fondo.

Las lámparas de interior están encendidas también de día, que es cuando más contraste hay
entre el exterior al sol y el interior en penumbra. Las farolas se movieron a los huecos que
dejan las estructuras, y el sol de la versión GPU subió a ~59° desde el sureste, para que la
sombra de cada techo caiga casi entera debajo de él, como a mediodía.

![techos de día y de noche](capturas/gpu_techos_dia_noche.png)
![interior de la caseta](capturas/gpu_caseta.png)

## Iluminación global (tecla G)

Sin ella, lo que no ve ninguna luz directa sólo recibe una luz ambiente constante (oscurecida
por la oclusión ambiental): bajo un techo todo queda gris oscuro y uniforme. En la realidad, la
luz rebota: el suelo al sol ilumina la cara de abajo del techo, y la lámpara de la caseta
ilumina las paredes, que a su vez iluminan el suelo.

- **Un rebote difuso**: desde el primer punto que ve la cámara sale un rayo en una dirección al
  azar repartida como la luz difusa (más hacia la normal). Si choca con algo, trae la luz
  directa de ese punto (sol con su sombra, lámparas, con ReSTIR si está activo) por su color:
  la luz que rebota. Si escapa, trae la del cielo. Sustituye a la luz ambiente y a la
  oclusión ambiental (lo que tapa el cielo ya no deja pasar su luz).
- **Acumulación en el tiempo**: un rayo por píxel es mucho ruido, así que el resultado se
  mezcla con el de ese mismo punto en los fotogramas anteriores (reproyectado con el
  movimiento, y desde cero si la superficie no coincide), hasta 16. Va en el mismo buffer que
  los reservorios de ReSTIR.
- Con 2 rayos había algo menos de grano, pero costaba bastante más; con 1 y la acumulación
  (y DLSS encima) apenas se nota la diferencia.
- **Menos grano sin más rayos**, medido contra una referencia casi sin ruido (32 rayos y 64
  fotogramas de historia): de 35.3 dB a 38.4–39.6 dB de PSNR, es decir, más o menos la mitad
  del error (a un tercio en la caseta).
  - Las direcciones de los rayos siguen en el tiempo una **secuencia de baja discrepancia**
    (R2, de Martin Roberts) desde un punto al azar por píxel, en vez de números independientes
    en cada fotograma: al acumular, los puntos quedan bien repartidos, sin huecos ni
    repeticiones, y la media converge antes.
  - Al reproyectar, la historia se toma del píxel y de sus **4 vecinos en cruz**, sólo de los
    que eran la misma superficie (normal y distancia parecidas). Con los 9 de un 3×3 quitaba
    casi lo mismo y costaba ~0.4 ms más con DLSS; con la cruz, el coste queda dentro del ruido de
    medida.

  Antes (izquierda) y después (derecha), el mismo fotograma:

  ![menos grano](capturas/gpu_gi_grano.png)

| Vista, DLSS Performance (rayos) | Sin GI | GI, 2 rayos | GI, 1 rayo |
|---|---|---|---|
| Pérgolas | 2.35 ms | 4.71 ms | 3.75 ms |
| Caseta | 2.63 ms | 5.81 ms | 4.20 ms |

Sin (izquierda) y con (derecha) iluminación global:

![GI en la caseta](capturas/gpu_gi_caseta.png)
![GI bajo las pérgolas](capturas/gpu_gi_techos.png)

## Cielo con nubes

- **Cielo de día** con los colores de uno despejado de verano (sacados de fotos, en sRGB y
  pasados a lineal): azul profundo e intenso en el cenit, más claro a media altura y azul
  pálido en el horizonte, halo cálido alrededor del sol (dispersión de Mie) y el disco del sol. Se probó el modelo
  analítico de Preetham (1999), pero con este tonemap salía grisáceo y con el horizonte
  violeta.
- **Nubes volumétricas horneadas en una textura** (`gpu/shaders/clouds.comp`). Las nubes no
  cambian de un fotograma a otro, así que no se calculan en cada píxel: se hornean en una
  textura de 3072×3072 que cubre todo el cielo (la media esfera desplegada en un cuadrado, un
  hemioctaedro: ~21 texels por grado en todas direcciones, 1 por píxel de pantalla), y el
  raytracer sólo la lee. Eso permite nubes de verdad,
  mucho más caras de calcular:
  - Una capa entre 1400 y 3400 m sobre la curvatura de la Tierra (las nubes lejanas convergen
    en el horizonte en vez de estirarse). Llegan hasta donde se verían de verdad: una base a
    1400 m se pierde tras la curvatura a ~133 km. El aire las va borrando poco a poco (a 60 km
    queda algo más de la mitad), y el detalle y las nubes pequeñas se apagan con la distancia:
    apiñados en pocos píxeles parecían ruido. Lejos hay además torres más altas (hasta 5 km), que
    se ven de perfil, unas detrás de otras, cerrando la cúpula.
  - **Forma de coliflor**: la densidad se esculpe con ruido de Worley invertido (la distancia al
    punto más próximo de unos repartidos al azar: esferas apretadas con pliegues entre ellas), de
    1300 m a 10 m. Cada escala le quita un poco a la anterior, y quedan bultos sobre bultos con el
    borde quebrado, como en un cúmulo. Antes era un ruido liso deformado por otro, y las nubes
    parecían de plastilina. El ruido está en una textura 3D de 128³ que se calcula al arrancar
    (`cloud_noise.comp`).
  - **Reparto por tipos**: cada zona de 5 a 20 km tiene su tiempo. Donde está despejado hay claros
    amplios y alguna nubecita; a medias, muchas pequeñas, bajas y dispersas; cargado, cúmulos
    grandes en grupos. Con un solo tipo en todas partes salía un empedrado regular. La cobertura
    baja con la distancia, porque de refilón la vista cruza muchas nubes y tapa los huecos. La
    base es casi plana pero deshilachada, y las torres suben como columnas y acaban en cúpula (la
    altura es de la nube entera; si depende de lo cerca que se está del centro, salen conos).
    Todo eso va en un "mapa del tiempo" visto desde arriba (`cloud_map.comp`), calculado una vez
    por cielo: hacerlo en cada paso de cada rayo salía mucho más caro.
  - **Azar**: los contornos se deforman a dos escalas, el viento inclina las torres y cada nube
    tiene su edad: las que crecen son coliflor nítida y las que se deshacen, hebras retorcidas
    cada vez más translúcidas.
  - El contorno de cada nube cambia con la altura, según un ruido 3D: el mapa es plano y, tal cual,
    subían rectas como cortadas con un molde, y de canto se veía una pared.
  - **Gigantes al fondo**: de vez en cuando, a más de 20 km, un cúmulo de 6 a 9 km de alto: un
    racimo de torres que se estrecha hacia arriba, tallado en 3D por bultos de 2 km a 500 m. (Dando
    sólo la altura de cada punto salían peñascos de paredes lisas.)
  - Un velo muy tenue de cirros a 8 km.
  - **El horizonte del mar**: antes todo se fundía con una bruma a 80 m, para disimular que los
    objetos aparecen de golpe, y eso borraba también el horizonte y el pie de las nubes. Ahora sólo
    los objetos se vuelven transparentes en ese límite. El mar lejano refleja la media de una zona
    de cielo, precalculada por rumbos en cada fotograma (`sea_sky.comp`): en cada píxel caben miles
    de olas, y con un rayo por píxel salía moteado.
  - **Sombra propia**: pasos de 7 a 26 m (algo más, muy lejos) dentro de la nube y, cada dos, 9 hacia el sol con el
    relieve de verdad, así que cada bulto da sombra al siguiente. Con una versión simplificada de
    la nube para esa cuenta (lo que había antes) las grietas no existían y parecía aerografiada.
  - **Dónde empieza la nube** se busca por bisección. Si no, cada rayo la descubre a una profundidad
    distinta, la primera muestra de luz sale más clara o más oscura, y con zoom se ven curvas de
    nivel, como huellas dactilares.
  - **Dispersión múltiple** en dos partes: cerca de la superficie, tres octavas con cada vez menos
    absorción y fase de Henyey-Greenstein menos direccional; en lo hondo, difusión: tras decenas
    de rebotes la luz no cae como exp(-τ) sino como 1 / (1 + 0,18 τ). Por eso la panza de un
    cúmulo es gris y no negra, y más clara donde la nube es fina.
  - **Luz del cielo con oclusión**: cuánta nube hay encima (los huecos ven menos cielo) y, por
    debajo, la luz rasante del horizonte, que modela los bultos de la panza.
  - **Contraste al sol**: con el sol de frente, media nube caía entre 218 y 230 de 255: la luz
    indirecta rellenaba las sombras y la curva de color aplastaba el resto contra el blanco. Ahora
    manda el sol, los pliegues hondos reciben menos luz, y los tonos claros se separan antes de la
    curva, sin tocar el blanco de las crestas.
  - Se rehace poco a poco: una textura nueva cada 100 s, un par de filas por fotograma y a la vez
    que se trazan los rayos (~0,35 ms a 60 fps, la mitad a 120). Al completarse entra fundiéndose
    con la actual durante los 100 s siguientes. El viento no espera: al leer, cada textura se
    desplaza lo que han avanzado las nubes desde que se horneó, así que se mueven en cada
    fotograma y las dos que se funden coinciden. Junto al
    cielo se guarda a qué distancia está cada nube, muy a grandes rasgos: una torre a 25 km y una
    nubecita a 5 km no se desplazan lo mismo.
  - Cuando cambia el sol (día / noche) se hornea en ese fotograma un cielo provisional con 1 de
    cada 64 texels (~35 ms) y el definitivo en el par de segundos siguiente. Entero de una vez
    la imagen se congelaría un momento. (No hacen falta normales para reiluminarla: en una
    nube la luz depende de cuánta nube hay entre cada punto y el sol, no de una superficie.)
  - Antes era de 4096×512 en (acimut, altura): mirando hacia arriba cada texel medía 2 píxeles de
    ancho y hasta 5 de alto. Y subir sólo la resolución no bastaba: con 56 pasos fijos, cada uno
    medía ~100 m sobre la cabeza y 200 m hacia el horizonte, y al afinar los bordes las nubes
    salían a rayas; de ahí el paso adaptado.
  - De noche, iluminadas por la luna, tapan las estrellas.
  - Leerlas en vez de calcularlas dejó el valle en ~6–7 ms de rayos con DLSS (antes ~8).

![nubes volumétricas](capturas/gpu_nubes.png)
![nubes sobre el mar](capturas/gpu_nubes_mar.png)

![día](capturas/gpu_dia.png)
![noche](capturas/gpu_noche.png)

## Paleta natural (día y noche)

La primera paleta se veía lavada, en tonos pastel. Las causas y los cambios:

- **Tonemap fílmico** en vez de Reinhard. `x / (1 + x)` aplasta las altas luces y lo desatura
  todo hacia un pastel. La curva ACES (aproximación de Narkowicz) es una S como la de la
  película: contraste en las sombras, medios tonos saturados y altas luces que llegan al
  blanco poco a poco. Con una exposición distinta de día (0.9) y de noche (1.6).
- **Cielo**: ver "Cielo con nubes". De noche, azul marino casi negro con el horizonte algo más
  claro.
- **Bruma hacia el color del horizonte** en esa dirección, no hacia el del cielo detrás (que
  mirando hacia abajo era el de bajo el horizonte): lo lejano se funde con el horizonte, como
  en la realidad.
- **Luz**: sol algo cálido y luz ambiente de cielo azulada, en vez de blancas las dos.
- **Mar** de azul verdoso más profundo.
- **Pintura con Fresnel**: el barniz refleja ~5 % de frente y casi todo de refilón. Con una
  reflectividad fija del 35 %, el cielo claro reflejado encima volvía rosa el coche rojo.
- **Colores de los objetos**: una paleta de pigmentos naturales (terracota, ocre, oliva,
  salvia, azul marino, verde azulado, burdeos, crema, pizarra, óxido) en vez de cualquier tono
  mezclado con mucho gris claro (0.55 + 0.45·cos), que daba colores caramelo. Está en el
  código compartido, así que la versión CPU dibuja los mismos colores.
- **De día, farolas y farolillos apagados**: las bombillas son esferas mate (los farolillos,
  de papel de su color) y no hay luces puntuales, que de día no se notarían (y de paso se
  ahorran sus rayos). De noche, el brillo visible de las bombillas se bajó para que la curva
  fílmica conserve su color en vez de quemarlas a blanco.

Antes (izquierda) y después (derecha), de día:

![paleta antes y después](capturas/gpu_paleta_antes_despues.png)

## Suavizado sin DLSS: TAA y supermuestreo

Con un rayo por píxel, los reflejos en el agua (que cambian de un píxel al vecino) y los
bordes salen con ruido y escalones. Hay tres formas de suavizarlo, que se comparan con la
tecla Espacio (`capturas/gpu_suavizado.png`):

| Modo (1080p, sin vsync) | Rayos | Suavizado | fps | Resultado |
|---|---|---|---|---|
| Nativo (1 rayo/píxel) | 1.6 ms | — | ~470 | ruido en los reflejos, escalones |
| **Nativo + TAA** | 1.9 ms | 0.4 ms | **~390** | suave, como DLSS |
| Nativo + SSAA ×4 | 6.4 ms | — | ~140 | mejor, pero aún con algo de ruido |
| DLSS Performance | 0.5 ms | 3–4 ms | ~215 | suave |

- **TAA** (`gpu/shaders/taa.comp`) es DLSS sin la red neuronal: el rayo de cada píxel
  cambia de posición dentro del píxel en cada fotograma (jitter), y el resultado se mezcla
  (10 % nuevo, 90 % historial) con el del fotograma anterior, buscado con los motion
  vectors. Para no dejar estelas, el historial se recorta al rango de colores que tienen
  ahora el píxel y sus vecinos (variance clipping en YCoCg).
- **SSAA ×4** lanza 4 rayos por píxel en rejilla rotada: es lo más fiel, pero cuesta 4
  veces más y 4 muestras no bastan para unos reflejos tan caóticos.

## La plataforma de noche

En el centro del mar hay una plataforma de 10×10 con **mosaico de azulejos** procedural
(teselas de colores con juntas de cemento; cada tesela tiene su color y una ligera
inclinación, como el vidriado real, y se filtra con el ray cone para que las juntas no
parpadeen a lo lejos), con un coche encima girando como en un escaparate.

- **Noche** (por defecto; N alterna con el día): cielo con estrellas y luna, luz de luna
  tenue y azulada y muy poca luz ambiente.
- **Luces puntuales**: 4 farolas cálidas en las esquinas y 3 farolillos de colores que
  flotan y giran alrededor. Cada una ilumina con caída 1/d² hasta su alcance y lanza su
  propio rayo de sombra; las bombillas se ven y se reflejan en el agua y los azulejos, pero
  no hacen sombra (van en una máscara de instancia aparte).
- La plataforma y los postes son cajas procedurales sobre el mismo BLAS de caja que las
  esferas: el shader decide si intersecar una esfera o una caja según el tipo del objeto.

Con las 7 luces el trazado de rayos pasa de ~0.5 a ~4 ms a 960×540 (un rayo de sombra por
luz y por rebote), y ahí DLSS empieza a tener más sentido que en la escena de día.

### Luces que brillan de verdad

Una bombilla es cientos de veces más brillante que lo que ilumina, y la pantalla sólo llega a
"blanco": pintada de blanco parece una pelota. Lo que la hace verse encendida es la luz que se
derrama alrededor, dispersada en la lente o en el ojo (`gpu/shaders/bloom.comp`):

- Las bombillas tienen una intensidad alta, y **toda la cadena trabaja con luz (HDR)**: el raytracer,
  DLSS (con su modo HDR) y el TAA. La curva de color se aplica al final. Antes iba al principio, y las
  luces más finas que un píxel (los LED de un faro, un tubo reflejado en una carrocería) se promediaban
  ya recortadas al blanco: salían grises.
- Lo que brilla de verdad (luces, el sol, la luna en el agua; no una pared blanca al sol) se reduce a la
  mitad ocho veces y se vuelve a sumar de menor a mayor, cada nivel con algo menos de peso: un núcleo
  intenso pegado a la luz y una cola larga y tenue.
- Se probó una estrella de difracción y se quitó: parecía un filtro de cámara.

Las farolas tienen dos brazos con una tira de LED cada uno. Coste: 0,2–0,3 ms.

![luces](capturas/gpu_luces.png)

## El coche: modelos con materiales y texturas

En el centro de la plataforma está **"Car Concept"**: 213.347 triángulos, 29 materiales y
texturas PNG dentro de un `.glb`.

> Car Concept © 2024 Darmstadt Graphics Group GmbH, modelo y texturas de **Eric Chadwick**,
> de [KhronosGroup/glTF-Sample-Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CarConcept),
> con licencia [CC-BY 4.0](https://creativecommons.org/licenses/by/4.0/). Los logos de
> Khronos que lleva son marcas registradas y quedan fuera de esa licencia
> (ver `assets/carconcept/LICENSE.md`).

El primer coche, **"Red car"** de eubz (OpenGameArt, CC0; 442 triángulos, `.obj` + `.mtl` +
texturas `.tga`), sigue en `assets/redcar/` y se puede poner con `--centro`.

- **Cargador .obj**: además de posiciones y normales, lee las coordenadas de textura
  (`vt`), los grupos de material (`usemtl`) y el `.mtl` (`Kd`, `map_Kd`). Las normales y
  UVs se guardan **por esquina** de triángulo y no por vértice, porque un vértice puede
  tener una normal distinta en cada cara (aristas vivas) o una UV distinta a cada lado de
  una costura de la textura.
- **Cargador glTF** (`src/mesh_gltf.cpp`, con cgltf): glTF es una escena con nodos en
  árbol, cada uno con su transformación, que apuntan a mallas partidas en primitivas (un
  trozo por material). Se aplana todo en una sola malla, con cada triángulo ya en el espacio
  de la escena (las normales con la matriz de cofactores, y si la escala es negativa se da
  la vuelta al orden de las esquinas). Las texturas van incrustadas como PNG y se leen con
  libpng y libjpeg.
- **De PBR a nuestro modelo**: los materiales glTF tienen color base, metálico, rugosidad,
  barniz, transmisión... y el raytracer sólo color + reflectividad + emisión. La regla: los
  metales reflejan más cuanto más pulidos (llantas, retrovisores casi espejo); la pintura
  con barniz (clearcoat) mantiene su color y refleja ~0.35; el cristal es **transparente**
  (ver abajo); los faros y pilotos **emiten luz** propia.
  Para el `.mtl` del Red car, que no dice nada del brillo, se usa el nombre del material.
- **Varias mallas**: cada malla tiene su BLAS, y sus normales, UVs y materiales van todos
  seguidos en unos buffers globales; cada instancia guarda dónde empiezan sus triángulos, y
  el triángulo que da el hardware (`PrimitiveIndex`) se suma a ese desplazamiento.
- **Texturas en un array**: todas las texturas son capas de una sola imagen
  (`sampler2DArray`, en sRGB) y el material dice qué capa usar. Los mipmaps se calculan en
  la CPU promediando en lineal (si se promedia en sRGB, los mips salen más oscuros).
- **Nivel de mip con el ray cone** (Ray Tracing Gems, cap. 20): en un raytracer no hay
  derivadas de pantalla como en la rasterización, así que el nivel sale del ancho del cono
  en el impacto, de cuántos texels hay por unidad de superficie en ese triángulo (precalculado)
  y del ángulo con que el rayo ve la superficie. Así las texturas no parpadean de lejos ni
  en los reflejos.

### Cristal transparente

Las ventanillas dejan ver el interior (asientos, volante, jaula antivuelco):

- El cristal es una **lámina fina**: el rayo lo atraviesa sin desviarse (en un cristal
  plano de pocos milímetros la refracción casi no se nota) y toma su tinte. Atravesarlo no
  cuenta como rebote.
- Una parte de la luz se **refleja** según el ángulo (Fresnel, aproximación de Schlick: un
  4 % de frente y casi todo de refilón), con un rayo aparte de un solo impacto; el camino
  principal sigue a través.
- La luz de las farolas y de la luna **entra en el coche**: los triángulos de cristal van en
  su propio BLAS y en una instancia con otra máscara (0x04), y los rayos de sombra y de
  oclusión sólo miran la máscara de lo sólido. Así el resto del coche sigue siendo opaco
  para el hardware; marcar toda la malla como no opaca y decidir en el shader en cada
  impacto funcionaba, pero costaba mucho más.

![cristal transparente](capturas/gpu_cristal.png)

### Mapas de normales

Una textura cuyos texels no son colores sino **normales**: inclinan la superficie a escala
de píxel sin añadir triángulos. Así el neumático tiene dibujo en la banda de rodadura, la
tapicería tiene trama y la pintura tiene copos metálicos. Tecla **B** para compararlo.

- Cada texel es una normal en el **espacio tangente** (x hacia donde crece u, y hacia donde
  crece v, z hacia fuera). Para pasarla al mundo hace falta la base tangente-bitangente-normal
  en cada punto: las tangentes vienen en el glTF (y si no, se calculan con cómo cambian las
  UV sobre el triángulo) y se interpolan por esquina como las normales.
- Cada textura tiene su propia **transformación de UV** (`KHR_texture_transform`): la
  tapicería repite su mapa ×200, la pintura ×30. Las UV se guardan tal cual y cada material
  lleva sus dos transformaciones (color y normales); el nivel de mip suma el log2 de cuánto
  se repite la textura, y si está girada la base tangente se gira con ella.
- Los mapas de normales van en un **segundo array de texturas lineal** (`UNORM`): si fueran
  sRGB como los de color, la GPU "corregiría" las normales y saldrían torcidas.
- **Pintura con barniz**: los copos están debajo del barniz, así que inclinan la luz difusa y
  el brillo, pero el reflejo sale del barniz liso de encima. Si el reflejo también usa la
  normal con copos, la pintura parece arena (fue lo primero que salió).

![sin y con mapas de normales](capturas/gpu_mapas_normales.png)

Pasar de 442 a 213.000 triángulos **no cambia el tiempo de los rayos** (~1.7–2 ms a
960×540): el BLAS es un BVH, así que cada rayo hace ~log₂(n) pasos y no n, y lo recorren los
RT cores. Lo que crece es la memoria (~25 MB entre BLAS y datos por esquina) y la carga (0.15 s).

![coche](capturas/gpu_coche.png)
![detalle de la rueda y el retrovisor](capturas/gpu_coche_detalle.png)

## Oclusión ambiental (RTAO)

En el primer impacto de cada píxel se lanzan 4 rayos cortos (radio 1.2) al azar en el
hemisferio de la normal; la fracción que choca con algo cercano es la oclusión, y oscurece
la luz ambiente (y a medias la de las luces): el interior del asa, la base de la tetera
sobre los azulejos, la parte de abajo de las esferas. Es lo que el SSAO de los juegos
aproxima con el buffer de profundidad, pero aquí con la geometría de verdad. Con 4 rayos
sale ruido, pero las direcciones cambian en cada fotograma y TAA o DLSS lo promedian.
Cuesta menos de 0.5 ms a 1080p (`capturas/gpu_oclusion_ambiental.png`).

## Arquitectura del motor GPU

El motor está repartido en piezas pequeñas con una responsabilidad cada una, para que se
pueda añadir un escenario, un material o un efecto sin tocar el resto.

Las carpetas de `gpu/src/` van por capas, y cada una sólo usa las de debajo: `app` → `edit` → `scenes`, `city` → `render` → `assets` → `gpu`.

### Un fotograma

```
App::run (app/app.cpp)              teclas, cámara -> FrameInput
  GpuRenderer::record               (render/renderer.cpp)
    Scenario::build                 el escenario activo pone objetos y luces
    SceneLayer::build               y encima, las entidades de la escena editable
      InstanceBuilder               instancias del TLAS + objs[] del shader
    writeLights                     qué luces tocan cada celda del suelo
    fillFrameUniform                cámara, sol, cielo (render/frame_uniform.cpp)
    Tlas::build                     el TLAS del fotograma (los BLAS ya están hechos)
    raytrace.comp                   un hilo por píxel: color, profundidad, motion vectors
  DLSS / TAA                        suavizado y escalado
  CameraPass, BloomPass             exposición, nitidez, resplandor y curva de color
  Overlay::present                  panel y a pantalla
```

### Añadir un escenario

1. Un archivo en `scenes/` con una clase que herede de `Scenario`. `info()` dice cómo es (nombre, programa de rayos, si tiene cielo, mar,
   bruma...) y `build()` pone lo que hay en cada fotograma.
2. Una línea en `makeScenarios()` (`scenes/scenario.cpp`). Con eso ya sale en Tab, en el panel, en `--escenario` y en el benchmark.
3. Sólo si le hace falta: `load()` para sus modelos, `start()` para la cámara, `grade()` para su acabado, `panel()` para sus controles y
   `describe()` para decir qué es cada objeto suyo.

Nadie más pregunta qué escenario está puesto. El shader sabe qué suelo y qué cielo poner por `F.camRight.w` (`ScenarioInfo::shader`).
Los tipos de objeto y de material (`ObjKind`, `ObjMaterial` en `gpu_types.h`) son los que entiende el shader; un material nuevo es un
valor más ahí y su rama en `shadeSurface()` (`shaders/rt/materials.glsl`).

### Lo quieto y lo que se mueve

- `InstanceBuilder::add` escribe un objeto entero en cada fotograma, con su sitio anterior: es para lo que se mueve.
- `InstanceBatch` es un lote de objetos quietos. Se prepara una vez, sus datos se quedan en la tarjeta y en cada fotograma sólo se elige
  cuáles entran. `cull()` (`render/culling.cpp`) mira 16 esferas a la vez con AVX-512 (u 8 con AVX2) y deja una máscara de bits por cada 64
  objetos; el lote recorre los bits encendidos y copia sus instancias, de 64 bytes, directamente a la memoria de la tarjeta.

En la ciudad cada manzana son tres lotes. Hay unos 100 000 objetos cargados y se eligen 34 000 en medio milisegundo.

### Preparado para un editor de escenas (`edit/`)

Todavía no hay editor, pero sí todo lo que necesita debajo:

- *`SceneDocument`*: las entidades (mallas de la biblioteca, cajas, esferas, luces y grupos, con padres e hijos) y lo que se ha escondido del
  escenario. Todo cambio pasa por él, así que se deshace y se rehace; arrastrar un control cuenta como un solo paso. No sabe nada de
  Vulkan ni de la ventana.
- *`scene_file`*: el archivo `.escena`, de texto. Lo que una versión no entiende lo conserva al guardar.
- *`SceneLayer`*: dibuja el documento encima de cualquier escenario. Quieto no cuesta nada (es un lote); lo que se mueve lleva sus motion
  vectors.
- *`ObjectId`*: cada objeto sabe quién es. `pick.comp` lanza un rayo donde se pulsa y dice qué hay. Los de la ciudad, que genera sola, tienen un
  número que sale de qué son y dónde están: vale de una sesión a otra, y por eso se puede esconder una palmera o convertir un coche
  aparcado en una entidad (`SceneDocument::adopt`).
- *`MeshLibrary::find`*: las mallas se piden por su nombre, como `ciudad/mercedes_a45` o `coche`.

En el panel (F1 → Escena) hay lo mínimo para comprobarlo: con el botón derecho se señala un objeto, y se puede esconder, hacerlo editable,
moverlo, duplicarlo, deshacer, guardar y abrir. También con `--escena archivo.escena`, y en el benchmark `--senalar x y` dice qué hay en ese
punto (de 0 a 1).

Lo que falta para un editor: tiradores para mover y girar con el ratón, resaltar lo señalado, y listas de entidades y de mallas. Límites
conocidos: esconder una farola de la ciudad no apaga su luz; las luces añadidas a la ciudad sólo alumbran de noche; y una malla sólo está
disponible mientras está cargado el escenario que la trae.

### El shader, por módulos

`raytrace.comp` sólo tiene `main()`; el resto son includes de `shaders/rt/`, en orden de
dependencias (cada uno usa sólo lo de los anteriores):

| Módulo | Qué hace |
|---|---|
| `bindings.glsl` | descriptores, structs compartidas con C++ y constantes |
| `camera.glsl` | rayos primarios, proyección (motion vectors), profundidad |
| `geometry.glsl` | esfera y caja analíticas, la struct `Hit` |
| `mesh_textures.glsl` | texturas de las mallas: mip, mapa de normales, recorte por alfa |
| `valley.glsl` | el terreno del valle (campo de alturas) y el pasto |
| `optics.glsl` | Fresnel dieléctrico, película fina, cuarzo |
| `scene.glsl` | `intersectScene()` (TLAS + suelo) y rayos de sombra |
| `sky.glsl` | cielo de día y de noche con las nubes horneadas |
| `ao.glsl` | números al azar y oclusión ambiental |
| `lighting.glsl` | sol, luna y luces puntuales |
| `restir.glsl` | ReSTIR para las luces puntuales |
| `sea.glsl` | el mar: oleaje fino, color y destellos |
| `materials.glsl` | mosaico, materiales de malla, `shadeSurface()` |
| `shade.glsl` | bruma y sombreado de un impacto (reflejos) |
| `gi.glsl` | un rebote difuso con acumulación temporal |
| `path.glsl` | el camino de un píxel: rebotes, cristal, refracción, burbujas |
| `interior.glsl` | interiores: luces de área, materiales físicos y su `tracePath()` |
| `post.glsl` | exposición y visión nocturna (la curva de color va al final, en `bloom.comp`) |

Se compila dos veces: al aire libre y, con `RT_INTERIOR`, para interiores; ahí `interior.glsl`
sustituye al cielo, el valle, ReSTIR, los materiales, la GI y el camino. Así ninguno paga lo del otro.

Las texturas de las mallas son un array de descriptores (`textures[512]`, comprimidas en BC7), cada una con su
tamaño; antes eran capas de una sola imagen, reescaladas a la mayor.

CMake recompila los shaders si cambia cualquier `.glsl`.

### Rendimiento: qué se probó y qué dio

Medido intercalando el programa de antes y el de después, con la tarjeta fría (en un portátil la temperatura mueve los tiempos hasta un
15 %; el coste del DLSS, que es fijo, delata a qué frecuencia va). Ciudad, DLSS Performance a 1080p, tiempo real por fotograma:

| Vista | antes | después | CPU de instancias |
|---|---|---|---|
| Calle de casas | 15,8 ms | 14,2 ms | 1,5 → 0,8 ms |
| Barrio desde el aire | 20,5 ms | 18,0 ms | 1,6 → 0,8 ms |
| Calle con coches de cerca | 19,4 ms | 17,3 ms | 1,3 → 0,7 ms |
| Paseo marítimo | 15,6 ms | 13,9 ms | 1,4 → 0,6 ms |
| Calle de noche | 23,2 ms | 20,9 ms | 2,1 → 0,7 ms |

Lo que sirvió:

- *Los datos del fotograma, en la memoria de la tarjeta* (`Memory::Shared`, con Resizable BAR): las instancias se leían por PCIe al construir el
  TLAS, que baja de 2,3 a 0,8 ms.
- *Lotes quietos y descarte con SIMD y máscaras de bits*: la mitad de CPU.
- *Las farolas, repartidas una sola vez*: sólo se añaden los faros de los coches.
- *Todo lo de un triángulo en un registro de 56 bytes*, en vez de en cuatro tablas: un rayo que rebota toca una o dos líneas de caché.
- *Una pregunta al sol por píxel y no tres*, y lo que ya ha convergido se recalcula menos veces.

Lo que no, y por qué:

- *Micromapas de opacidad* (`VK_EXT_opacity_micromap`): 0 %. En las RTX 30 los emula el controlador; el hardware llega con las 40.
- *Partir las hojas en trozos macizos y huecos*: 2 % a cambio de triplicar la geometría. Preguntar al shader no era lo caro; lo caro es
  atravesar capas de hojas. Se queda la versión gratis: los triángulos enteros que están vacíos se tiran (`assets/opacity.h`).
- *Unir la parte maciza y la recortada en una estructura*: 3 % más lento.
- *TLAS optimizado para trazar* en vez de para construir: igual.

#### La primera optimización (valle, DLSS Performance)

| | Antes | Después |
|---|---|---|
| CPU de instancias (ahora medida entera) | ~1.7 ms | ~0.4 ms |
| Instancias de pasto (recorte por campo de visión) | 10.290 | 5.422 |
| TLAS | 0.92 ms | 0.65 ms |
| Rayos (GI en tablero de ajedrez, bruma sólo si la hay) | 8.0 ms | 6.8–7.7 ms |

Medido con `--bench`, que ahora imprime también el tiempo real por fotograma y el número de
instancias. Los tiempos varían ±10 % si hay otros programas usando la GPU (grabación,
vídeo). Presentación: MAILBOX si existe, si no FIFO_RELAXED (con FIFO puro, un fotograma que
llegaba tarde esperaba un refresco entero y se notaban tirones).

## Licencia

El código es de jason-devcode, con licencia [MIT](LICENSE). Los modelos, texturas y bibliotecas de terceros
conservan la suya: Car Concept (CC-BY 4.0, Eric Chadwick), Red Car (CC0), Poly Haven (CC0), cgltf y Dear ImGui
(MIT) y el SDK de DLSS (licencia de NVIDIA, no incluido).
