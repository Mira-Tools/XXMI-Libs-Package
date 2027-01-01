#pragma once
// Adapted from src/motion/sway.* of Mira-Tools/SPF ef1a92f (MIT, see LICENSE-SPF): a spring for each bone of a chain
// that pulls its tip back to where the character's shape has it, held at its length and kept off the body by
// capsules. There the bones have names and a bind pose. Here the rig says what hangs from what, the shape is the
// one the game itself gives the clothes, and what a joint is made of decides how it swings. Keeping whole bones
// and not only their tips off the legs follows src/motion/chain.* of Mira-Tools/EFMR (MIT, see motion/LICENSE).
#include "rig.h"

// Hair, skirts, sleeves, capes and tails that swing with the dance. The game moves them for a character who stands.
namespace mira::rig {
class Swing {
public:
    // How a bone is turned against the reference pose, and where its joint is.
    struct Place {Quat turn{0,0,0,1};Vec3 at{};};
    // What a chain is pulled to: each bone as it would be with the body bone it hangs from in the reference pose. Where
    // a leg lifts it, how far that turned it and which way is out, and then it does not fall back inside.
    struct Goal : Place {Vec3 out{};float lift{};};
    // Chains whose joints are not known well enough, or that do not hang together, are left out.
    explicit Swing(const Rig &rig);
    size_t joints() const {return list.size();}
    size_t chains() const {return roots;}
    size_t refused() const {return left;}      // chains
    bool moves(int bone) const {const int j=own[size_t(bone)];return j>=0 && !list[size_t(j)].still;}

    // One frame. `body` has the bones of the body in component space. Both lists go by bones of the rig.
    void step(float seconds,std::span<const Place> body,std::span<const Goal> goals,bool legs);
    // Where a bone of a chain is now, in component space.
    const Place &at(int bone) const {return list[size_t(own[size_t(bone)])].now;}
    // The next step starts in the shape, at rest.
    void reset() {ready=false;}
private:
    enum Serves : uint8_t {Hair=1,Skirt=2,Both=3};
    // A point of the cloth that stays out of a capsule: part of the way from a joint to its tip, or halfway from there
    // to the same point of the chain beside it. `side` tells on which side of a leg it is.
    struct Touch {int other=-1;float share{},radius{};Vec3 side{};};
    // Those of one joint on one capsule, and how near the middles of the two have to be for any to count.
    struct Group {uint32_t capsule{},first{},count{};float reach{};};
    struct Joint {
        int bone{},tip=-1;           // the bone it leads to, -1 at the end of a chain
        int parent=-1,anchor{};      // a joint before it, and where the chain hangs
        int beside[2]{-1,-1};        // the joints of a skirt next to it, as deep in their chains
        float span[2]{};             // how far apart their tips may get
        Vec3 beyond{};               // to the end of the last bone, in the reference pose
        float speed{},damp{},limit{},limitCos{}; // radians a second, 1 stops without swinging, radians
        uint8_t serves{};
        bool wide{};                 // of a skirt
        bool still{};                // the game keeps it
        uint32_t groups{},groupCount{};
        // Of the frame: where it is against the joint before it, and its tip against it.
        Vec3 place{},reach{};
        Quat turn{},shape{};
        float length{};
        float swung{},swing{};       // of the spring in a step: the cosine, and the sine over its frequency, both fading
        Vec3 out{};float slack=-1;   // how far it may fall inside, as a part of its length, or -1 for anywhere
        Vec3 end{},velocity{},goal{}; // of the tip, and where the spring pulled it last
        Place now{};
    };
    struct Anchor {int bone{};Vec3 joint{};Place before{},now{},was{},at{};Vec3 pull{};};
    struct Capsule {
        int from{},to{};
        bool leg{};
        uint8_t serves{};
        float most{};
        Vec3 shift{},restA{},restB{};
        Vec3 a0{},b0{},a1{},b1{},a{},b{},line{};
        float size{};                // 1 over the square of its length
        Quat turn0{},turn1{},turn{};
    };
    std::vector<int> own;            // per bone of the rig, its joint or -1
    std::vector<Joint> list;         // parents first
    std::vector<Anchor> anchors;
    std::vector<Capsule> capsules;
    std::vector<Touch> touches;
    std::vector<Group> groups;
    size_t roots{},left{};
    float scale=1;                   // against the character that the sizes are made for
    bool ready{},legged{},met{};
    std::vector<Vec3> joint;         // of the rig

    void span(Vec3 middle);
    void settle(std::span<const Goal> goals);
    void look(std::span<const Place> body);
    void touch();
    void meet(std::span<const Goal> goals);
    void begin();
    void advance(float h,float progress);
};
}
