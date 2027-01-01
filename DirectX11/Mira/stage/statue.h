#pragma once
#include "../rig/dancer.h"
#include <algorithm>
#include <memory>
#include <vector>

// Characters that stand still in the pose of one moment. Every section goes on reading the bones it was shown with
// then, and the game animates on underneath. Needs no skeleton: what a section reads is kept as it is.
namespace mira::stage {
class Statues {
public:
    struct Piece {
        rig::Range range;
        uint32_t taken{};                    // the frame it was shown in
        uint64_t id{},before{};              // as the table of now and as the one of the last frame
        uint32_t bones{};
        std::unique_ptr<rig::Affine[]> rows;
    };
    // What the next frames are to do. A character that comes into view after the first of them is none of these.
    void want(bool on) {wanted=on;}
    // Once a frame, before the draws of frame `now`. `here` tells who is still around.
    template<class F> void step(uint32_t now,F &&here) {
        if (wanted && !held) since=now;
        if (!wanted && held) ended=now;
        held=wanted;
        // The frame after the last one still asks where everybody was.
        if (!held && ended!=now) all.clear();
        std::erase_if(all,[&](const auto &s) {return !here(s->actor);});
    }
    bool holding() const {return held || wanted;}
    bool busy() const {return held || !all.empty();}
    bool still() const {return held;}

    // Null for a section of somebody else.
    const Piece *find(uint32_t actor,const rig::Range &range) const {
        const auto *s=statue(actor);
        if (!s) return nullptr;
        for (const auto &p:s->pieces) if (p.range==range) return &p;
        return nullptr;
    }
    // Whether the bones this section is shown with now are to be kept.
    bool takes(uint32_t actor,uint32_t now) const {return held && (now<since+gather || statue(actor));}
    void keep(uint32_t actor,const rig::Range &range,uint32_t now,uint64_t id,uint64_t before,const float *rows,uint32_t bones) {
        auto *s=const_cast<Statue *>(statue(actor));
        if (!s) {
            all.push_back(std::make_unique<Statue>(Statue{actor,{}}));
            s=all.back().get();
        }
        s->pieces.push_back({range,now,id,before,bones,std::make_unique<rig::Affine[]>(tableSize)});
        std::copy_n(rows,size_t(bones)*12,s->pieces.back().rows[0].m);
    }
private:
    static constexpr uint32_t gather=6;      // frames in which everybody on screen is drawn, and known, once
    static constexpr size_t tableSize=256;
    struct Statue {uint32_t actor{};std::vector<Piece> pieces;};
    const Statue *statue(uint32_t actor) const {
        for (const auto &s:all) if (s->actor==actor) return s.get();
        return nullptr;
    }
    std::vector<std::unique_ptr<Statue>> all;
    bool wanted{},held{};
    uint32_t since{},ended{};
};
}
