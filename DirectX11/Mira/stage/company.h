#pragma once
#include <atomic>
#include <mutex>

// What the game layer (Mira/game/Guests.cpp) and the stage tell each other about characters that are only in the scene
// to dance. Each side writes from a thread of its own.
namespace mira::stage {
class Company {
public:
    // Where the player's own character stands, in the game's units, while others that may look like it are there too.
    void gather(float x,float y,float z) {
        std::lock_guard lock(guard);
        at[0]=x;at[1]=y;at[2]=z;
        here=true;
    }
    void leave() {here=false;}
    bool there() const {return here.load(std::memory_order_relaxed);}
    bool leader(float (&out)[3]) const {
        std::lock_guard lock(guard);
        for (int i=0;i<3;++i) out[i]=at[i];
        return here;
    }
    // Written by the stage: where everybody stands in the world is what the dance is built on, so nobody is to be moved.
    std::atomic<bool> dancing{};
private:
    mutable std::mutex guard;
    float at[3]{};
    std::atomic<bool> here{};
};
inline Company &company() {static auto &one=*new Company;return one;}
}
