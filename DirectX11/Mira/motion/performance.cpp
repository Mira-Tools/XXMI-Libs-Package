// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#include "performance.h"
#include <algorithm>
#include <stdexcept>

namespace mira::motion {
namespace {
std::unique_ptr<const Vmd> read(const std::filesystem::path &path) {
    try {return std::make_unique<const Vmd>(read_vmd(path));}
    catch (const std::exception &e) {
        const auto name=path.filename().u8string();
        throw std::runtime_error(std::string(reinterpret_cast<const char *>(name.data()),name.size())+": "+e.what());
    }
}
}
std::shared_ptr<const Performance> load_performance(const Set &set) {
    auto p=std::make_shared<Performance>();
    p->set=set;
    p->skeleton=standard_skeleton();
    if (!set.camera.empty()) p->cameraFile=read(set.camera);
    for (size_t i=0;i<set.motions.size();++i) {
        auto motion=read(set.motions[i]);
        if (motion->bones.empty() && motion->morphs.empty()) {
            // Names do not always tell a camera file from a motion.
            if (!p->cameraFile && !motion->camera.empty()) p->cameraFile=std::move(motion);
            continue;
        }
        Performance::Dancer d;
        d.motion=std::move(motion);
        if (i<set.faces.size() && !set.faces[i].empty()) d.face=read(set.faces[i]);
        d.solver=std::make_unique<const Solver>(p->skeleton,*d.motion);
        p->dancers.push_back(std::move(d));
    }
    if (p->cameraFile && !p->cameraFile->camera.empty()) p->camera=&p->cameraFile->camera;
    else if (!p->dancers.empty() && !p->dancers[0].motion->camera.empty()) p->camera=&p->dancers[0].motion->camera;
    if (p->dancers.empty() && !p->camera) throw std::runtime_error("no motion and no camera in the files");
    uint32_t last{};
    for (const auto &d:p->dancers) last=std::max({last,d.motion->last,d.face?d.face->last:0u});
    if (p->camera) last=std::max(last,p->camera->keys.back().frame);
    p->length=last/frameRate;
    if (!p->dancers.empty())
        if (const auto &unused=p->dancers[0].solver->unused;!unused.empty())
            p->note=std::to_string(unused.size())+" bone tracks without a counterpart";
    return p;
}
}
