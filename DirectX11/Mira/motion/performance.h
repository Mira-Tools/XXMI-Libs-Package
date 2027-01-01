// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "library.h"
#include "skeleton.h"
#include <memory>

namespace mira::motion {
// A set read into memory, ready to play. Immutable, so any thread may
// sample it.
struct Performance {
    Set set;
    Skeleton skeleton; // of the set's model, or the usual one
    struct Dancer {
        std::unique_ptr<const Vmd> motion,face; // face null: in the motion
        std::unique_ptr<const Solver> solver;
        const Vmd &expression() const {return face?*face:*motion;}
    };
    std::vector<Dancer> dancers;
    std::unique_ptr<const Vmd> cameraFile;
    const Track<CameraKey> *camera{}; // null without a camera
    double length{};
    std::string note; // what was left out, for the log
};
// Throws std::runtime_error with the file's name when a file is unusable.
std::shared_ptr<const Performance> load_performance(const Set &set);
}
