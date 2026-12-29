#include "engine.hpp"
#include <chrono>
#include <cstring>

static const size_t kCacheBytes = 768u << 20;

Engine::Engine(std::function<void()> cb) : onDone(std::move(cb)), th([this] { loop(); }) {}
Engine::~Engine() {
    { std::lock_guard<std::mutex> l(m); quit = true; }
    cv.notify_all();
    th.join();
}
void Engine::submit(Job job) {
    { std::lock_guard<std::mutex> l(m); next = std::move(job); pending = true; }
    cv.notify_all();
}
bool Engine::take(Result& out) {
    std::lock_guard<std::mutex> l(m);
    if (!fresh) return false;
    out = result;
    fresh = false;
    return true;
}
bool Engine::busy() { std::lock_guard<std::mutex> l(m); return pending || working; }
void Engine::wait() { std::unique_lock<std::mutex> l(m); idle.wait(l, [this] { return !pending && !working; }); }

void Engine::loop() {
    std::unique_lock<std::mutex> l(m);
    for (;;) {
        cv.wait(l, [this] { return quit || pending; });
        if (quit) return;
        Job job = std::move(next);
        next = Job();
        pending = false;
        working = true;
        l.unlock();
        Result r = run(job);
        job = Job();                    // let go of shared masks before reporting
        l.lock();
        result = std::move(r);
        working = false;
        fresh = true;
        idle.notify_all();
        l.unlock();
        if (onDone) onDone();
        l.lock();
    }
}

Result Engine::run(const Job& job) {
    auto t0 = std::chrono::steady_clock::now();
    if (job.src != lastSrc) { stages.clear(); lastSrc = job.src; }
    size_t n = job.fx.size(), same = 0;
    while (same < n && same < stages.size() && stages[same].rev == job.fx[same].rev) same++;
    size_t start = same;
    if (job.overlay >= 0) start = std::min(start, (size_t)job.overlay);   // its input is needed
    while (start > 0 && !stages[start - 1].img) start--;

    ImagePtr cur = start ? stages[start - 1].img : job.src;
    stages.resize(start);
    Result r;
    size_t bytes = job.src->p.size() * sizeof(Px);
    for (size_t i = start; i < n; i++) {
        const Effect& e = job.fx[i];
        if ((int)i == job.overlay) {
            auto sel = std::make_shared<std::vector<uint8_t>>();
            selection(e, *cur, *sel);
            r.overlay = sel;
        }
        // With little room, keep only the input of the effect being worked on.
        if (i > 0 && bytes * (i + 1) > kCacheBytes && i - 1 != same) stages[i - 1].img.reset();
        bool idle = false;
        if (e.on) {
            auto out = std::make_shared<Image>();
            applyEffect(e, *cur, *out);
            idle = !memcmp(cur->p.data(), out->p.data(), bytes);
            cur = out;
        }
        stages.push_back({e.rev, cur, idle});
    }
    r.img = cur;
    for (auto& s : stages) if (s.idle) r.idle.push_back(s.rev);
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}
