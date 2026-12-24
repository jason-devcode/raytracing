#include "city_stream.h"

#include <algorithm>
#include <cmath>

CityStream::CityStream(const CityLook& look, const CityCatalog& cat) : cityPlan(look), catalog(cat) {
    const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 2u, 4u);
    for (unsigned k = 0; k < n; ++k) workers.emplace_back([this] { work(); });
}

CityStream::~CityStream() {
    {
        std::lock_guard<std::mutex> g(lock);
        stop = true;
    }
    wake.notify_all();
    for (std::thread& t : workers) t.join();
}

void CityStream::work() {
    std::unique_lock<std::mutex> g(lock);
    while (true) {
        wake.wait(g, [this] { return stop || !jobs.empty(); });
        if (stop) return;
        const Job job = jobs.back();
        jobs.pop_back();
        g.unlock();
        auto block = std::make_shared<CityBlock>(cityPlan.build(job.key.first, job.key.second, job.detailed, catalog));
        g.lock();
        done.push_back(std::move(block));
    }
}

// Del punto al solar de la manzana, en planta.
float CityStream::distance(int i, int j, const Vec3& p) const {
    const float x1 = i < 0 ? cityPlan.avenueX(0) + 120 : cityPlan.avenueX(i), x0 = i < 0 ? cityPlan.avenueX(0) : cityPlan.avenueX(i + 1);
    const float z0 = cityPlan.streetZ(j), z1 = cityPlan.streetZ(j + 1);
    const float dx = std::max({x0 - p.x, p.x - x1, 0.0f}), dz = std::max({z0 - p.z, p.z - z1, 0.0f});
    return std::sqrt(dx * dx + dz * dz);
}

void CityStream::update(const Vec3& cam, float reach) {
    bool changed = false;
    {
        std::vector<std::shared_ptr<const CityBlock>> got;
        {
            std::lock_guard<std::mutex> g(lock);
            got.swap(done);
        }
        for (auto& b : got) {
            const auto it = entries.find({b->i, b->j});
            if (waiting) --waiting;
            if (it == entries.end() || (it->second.block && it->second.block->detailed == b->detailed)) continue;
            if (it->second.askedDetail != b->detailed) continue; // ya no se quiere así
            it->second.block = std::move(b);
            changed = true;
        }
    }
    // Qué hace falta: sólo hay que mirarlo cada pocos metros.
    const Vec3 d = cam - lastAt;
    if (d.x * d.x + d.z * d.z > 16.0f || reach != lastReach) {
        lastAt = cam;
        lastReach = reach;
        std::vector<Job> wanted;
        const int i0 = std::max(-1, cityPlan.avenueAt(cam.x + reach) - 1), i1 = std::min(CityPlan::kAvenues - 1, cityPlan.avenueAt(cam.x - reach) + 1);
        const int half = CityPlan::kStreets / 2, j0 = std::max(-half, cityPlan.streetAt(cam.z - reach) - 1), j1 = std::min(half - 1, cityPlan.streetAt(cam.z + reach) + 1);
        for (int i = i0; i <= i1; ++i)
            for (int j = j0; j <= j1; ++j) {
                const float r = distance(i, j, cam);
                Entry* e = nullptr;
                if (const auto it = entries.find({i, j}); it != entries.end()) e = &it->second;
                if (r > (e ? reach * 1.08f : reach)) continue;
                const bool detail = r < (e && e->askedDetail ? kDetail * 1.15f : kDetail); // con holgura, para no ir y venir
                if (!e) e = &entries[{i, j}];
                if (e->asked && e->askedDetail == detail) continue;
                e->asked = true;
                e->askedDetail = detail;
                wanted.push_back({{i, j}, detail, detail ? r - 1e4f : r}); // el detalle, antes que lo lejano
            }
        for (auto it = entries.begin(); it != entries.end();)
            if (distance(it->first.first, it->first.second, cam) > reach * 1.08f) {
                changed |= bool(it->second.block);
                it = entries.erase(it);
            } else {
                ++it;
            }
        if (!wanted.empty()) {
            waiting += wanted.size();
            {
                std::lock_guard<std::mutex> g(lock);
                // Lo pendiente que ya no se quiere, fuera.
                const size_t before = jobs.size();
                eraseIf(jobs, [&](const Job& a) {
                    const auto it = entries.find(a.key);
                    return it == entries.end() || it->second.askedDetail != a.detailed;
                });
                waiting -= std::min(waiting, before - jobs.size());
                jobs.insert(jobs.end(), wanted.begin(), wanted.end());
                std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.distance > b.distance; });
            }
            wake.notify_all();
        }
    }
    if (!changed) return;
    ++changes;
    ready.clear();
    for (const auto& [key, e] : entries)
        if (e.block) ready.push_back(e.block);
}

void CityStream::finish(const Vec3& cam, float reach) {
    update(cam, reach);
    while (waiting) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        update(cam, reach);
    }
}
