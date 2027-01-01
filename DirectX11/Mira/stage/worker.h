#pragma once
#include <windows.h>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace mira::stage {
// One quiet thread for everything that takes longer than a frame may: files, meshes and rigs. It starts with the
// first job. The runtime stays loaded for the life of the process, so the thread is never joined.
class Worker {
    struct State {
        std::mutex guard;
        std::condition_variable wake;
        std::deque<std::function<void()>> jobs;
        bool running{};
        size_t busy{};
    };
    std::shared_ptr<State> state=std::make_shared<State>();
public:
    void post(std::function<void()> job) {
        std::lock_guard lock(state->guard);
        state->jobs.push_back(std::move(job));
        ++state->busy;
        if (!state->running) {
            state->running=true;
            std::thread([s=state] {
                SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                for (;;) {
                    std::function<void()> next;
                    {
                        std::unique_lock wait(s->guard);
                        s->wake.wait(wait,[&] {return !s->jobs.empty();});
                        next=std::move(s->jobs.front());
                        s->jobs.pop_front();
                    }
                    // A job reports its own failures. Nothing may end the thread.
                    try {next();} catch (...) {}
                    std::lock_guard done(s->guard);
                    --s->busy;
                }
            }).detach();
        }
        state->wake.notify_one();
    }
    size_t waiting() const {std::lock_guard lock(state->guard);return state->busy;}
};
}
