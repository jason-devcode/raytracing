#include "scene_loader.h"
#include "mesh_library.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

bool SceneLoader::model(const std::string& path, const char* title, const std::vector<std::string>& moulds, const Upload& upload, std::string& err) {
    const auto t0 = std::chrono::steady_clock::now();
    const auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    Mesh mesh; // sólo hace falta mientras se sube
    mesh.gpuOnly = true;
    std::atomic<int> done{0}, total{0};
    std::atomic<bool> finished{false};
    bool ok = false;
    std::vector<Mesh> parts(moulds.size());
    std::thread worker([&] {
        ok = mesh.load(path, err);
        std::atomic<size_t> next{0};
        std::vector<std::thread> readers;
        for (int k = 0; k < 6 && ok; ++k)
            readers.emplace_back([&] {
                for (size_t i; (i = next++) < parts.size();) {
                    std::string e;
                    parts[i].gpuOnly = true;
                    if (!parts[i].load(path.substr(0, path.rfind('.')) + "_" + moulds[i] + ".glb", e)) std::fprintf(stderr, "Aviso: %s\n", e.c_str());
                }
            });
        for (std::thread& t : readers) t.join();
        if (ok) {
            std::vector<const Mesh*> all{&mesh};
            for (const Mesh& m : parts) all.push_back(&m);
            meshes.decodeTextures(all, done, total);
        }
        finished = true;
    });
    // Cuánto tarda en leerse el archivo no se sabe de antemano: se estima por su tamaño.
    std::error_code ec;
    const double guess = 0.4 + double(std::filesystem::file_size(path, ec)) / 350e6;
    while (!finished) {
        const float read = 0.5f * float(1.0 - std::exp(-1.6 * seconds() / guess));
        show(title, total ? 0.5f + 0.25f * float(done) / float(total) : read, total ? "Preparando texturas" : "Leyendo el modelo");
    }
    worker.join();
    size_t triangles = mesh.triangleCount();
    for (const Mesh& m : parts) triangles += m.triangleCount();
    if (!ok || !meshes.fits(triangles, err)) return false;
    int uploaded = 0;
    auto last = std::chrono::steady_clock::now();
    meshes.onProgress = [&] {
        ++uploaded;
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::milliseconds(30)) return;
        last = now;
        show(title, 0.75f + 0.25f * std::min(1.0f, float(uploaded) / float(std::max(1, int(total)))), "Subiendo a la tarjeta");
    };
    show(title, 0.75f, "Subiendo a la tarjeta");
    meshes.beginBatch();
    ok = upload(mesh, parts);
    meshes.endBatch();
    meshes.onProgress = nullptr;
    std::printf("%s: %s (%zu triángulos, %zu materiales) en %.1f s\n", title, path.c_str(), triangles, mesh.materials().size(), seconds());
    return ok;
}
