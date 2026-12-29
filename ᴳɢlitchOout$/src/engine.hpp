// Runs the effect stack on a background thread and always works on the newest
// request. Results of earlier effects are kept, so changing effect N only
// recomputes N and what follows it.
#pragma once
#include "effects.hpp"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

typedef std::shared_ptr<const Image> ImagePtr;

struct Job {
    ImagePtr src;
    std::vector<Effect> fx;
    int overlay = -1;                   // effect whose selection should be returned, or -1
};
struct Result {
    ImagePtr img;
    std::shared_ptr<const std::vector<uint8_t>> overlay;
    double ms = 0;
    std::vector<uint64_t> idle;         // revs of active effects that changed no pixel
};

class Engine {
public:
    explicit Engine(std::function<void()> onDone);
    ~Engine();
    void submit(Job job);
    bool take(Result& out);             // true if a new result arrived
    bool busy();
    void wait();                        // until everything submitted is finished
private:
    void loop();
    Result run(const Job& job);
    std::function<void()> onDone;
    std::mutex m;
    std::condition_variable cv, idle;
    bool quit = false, pending = false, working = false, fresh = false;
    Job next;
    Result result;
    // touched by the worker only
    struct Stage { uint64_t rev; ImagePtr img; bool idle; };
    std::vector<Stage> stages;
    ImagePtr lastSrc;
    std::thread th;
};
