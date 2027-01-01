#pragma once
#include "performance.h"

// Where the dancers of one work stand over time, without their steps: what has to grow when they are to keep more
// distance. In MMD units on the ground.
namespace mira::motion {
class Formation {
    std::vector<std::vector<Vec3>> places; // per dancer, `rate` a second
public:
    static constexpr double rate=5;
    static constexpr int reach=int(rate);  // samples a place is averaged over, either way: a second
    Formation()=default;
    // Evaluates the motions, which takes a moment for long ones. Empty for a single dancer.
    explicit Formation(const Performance &show);
    bool empty() const {return places.empty();}
    // Away from the middle of them all.
    Vec3 at(size_t dancer,double seconds) const;
};
}
