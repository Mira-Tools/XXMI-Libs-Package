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
// first job.
class Worker {
    struct State {
        std::mutex guard;
        std::condition_variable wake;
        std::deque<std::function<void()>> jobs;
        bool running{},over{};
        size_t busy{};
    };
    std::shared_ptr<State> state=std::make_shared<State>();
    std::thread thread;
public:
    Worker()=default;
    Worker(const Worker &)=delete;
    Worker &operator=(const Worker &)=delete;
    ~Worker() {close();}
    // Waits for the job at hand and drops the others, for a module that is about to be unloaded.
    void close() {
        {
            std::lock_guard lock(state->guard);
            state->over=true;
            state->jobs.clear();
        }
        state->wake.notify_one();
        if (thread.joinable()) thread.join();
    }
    void post(std::function<void()> job) {
        std::lock_guard lock(state->guard);
        if (state->over) return;
        state->jobs.push_back(std::move(job));
        ++state->busy;
        if (!state->running) {
            state->running=true;
            thread=std::thread([s=state] {
                SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                for (;;) {
                    std::function<void()> next;
                    {
                        std::unique_lock wait(s->guard);
                        s->wake.wait(wait,[&] {return s->over || !s->jobs.empty();});
                        if (s->over) return;
                        next=std::move(s->jobs.front());
                        s->jobs.pop_front();
                    }
                    // A job reports its own failures. Nothing may end the thread.
                    try {next();} catch (...) {}
                    std::lock_guard done(s->guard);
                    --s->busy;
                }
            });
        }
        state->wake.notify_one();
    }
    size_t waiting() const {std::lock_guard lock(state->guard);return state->busy;}
};
}
