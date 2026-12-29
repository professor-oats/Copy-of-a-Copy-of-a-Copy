// Splits [0, n) over the CPU cores and calls fn(begin, end) on each piece.
#pragma once
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

template <class F>
void parallelFor(int n, F fn) {
    int threads = std::min((int)std::max(1u, std::thread::hardware_concurrency()), 32);
    if (threads == 1 || n < 32) { if (n > 0) fn(0, n); return; }
    int chunk = std::max(8, n / (threads * 4));
    std::atomic<int> next{0};
    auto work = [&] {
        for (int a; (a = next.fetch_add(chunk)) < n;) fn(a, std::min(n, a + chunk));
    };
    std::vector<std::thread> pool;
    for (int i = 1; i < threads; i++) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
}
