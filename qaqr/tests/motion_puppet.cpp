// From tests/motion_puppet.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/puppet.cpp Mira/motion/contact.cpp Mira/motion/retarget.cpp Mira/motion/skeleton.cpp Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/puppet.h"
#include <cmath>
#include <iostream>

using namespace mira::motion;
using namespace mira::math;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
namespace {
float length(Vec3 v) {return std::sqrt(dot(v,v));}
bool near(Vec3 a,Vec3 b,float e=2e-3f) {return length(a-b)<e;}
struct Body {
    std::vector<GameBone> bones;
    int add(std::string name,int parent,Vec3 at) {
        const float n=float(bones.size());
        bones.push_back({std::move(name),parent,at,euler(17*n,-31*n,53*n)});
        return int(bones.size())-1;
    }
    int find(std::string_view name) const {
        for (size_t i=0;i<bones.size();++i) if (bones[i].name==name) return int(i);
        return -1;
    }
    Body() {
        const int pelvis=add("Bip001_Pelvis",add("Root",-1,{}),{0,.9f,0}),spine=add("Bip001_Spine",pelvis,{0,1,0}),chest=add("Bip001_Spine1",spine,{0,1.2f,0});
        add("Bip001_Head",add("Bip001_Neck",chest,{0,1.35f,0}),{0,1.45f,0});
        for (const bool left:{true,false}) {
            const float s=left?-1.f:1.f;
            const std::string g=left?"Bip001_L_":"Bip001_R_";
            add(g+"Hand",add(g+"Forearm",add(g+"UpperArm",add(g+"Clavicle",chest,{.03f*s,1.33f,0}),{.13f*s,1.32f,0}),{.36f*s,1.32f,-.02f}),{.58f*s,1.32f,0});
            add(g+"Foot",add(g+"Calf",add(g+"Thigh",pelvis,{.09f*s,.86f,0}),{.09f*s,.42f,.02f}),{.09f*s,.08f,-.02f});
        }
    }
};
}
int main() {
    Body body;
    const Figure rest(body.bones);
    const auto at=[&](const Figure &f,const char *bone) {return f.position[size_t(body.find(bone))];};
    Puppet puppet(body.bones);
    // The dancer faces +Z and is seen from the front.
    const auto look=[&](Vec3 at) {return puppet.pick(rest,{{at.x,at.y,5},{0,0,-1}});};
    CHECK(look({-.58f,1.32f,0}).part==Puppet::LeftHand && look({.25f,1.32f,0}).part==Puppet::RightHand && look({-.09f,.5f,0}).part==Puppet::LeftFoot);
    CHECK(look({0,1.45f,0}).part==Puppet::Head && look({0,1.1f,0}).part==Puppet::Chest && look({.02f,.92f,0}).part==Puppet::Hips);
    CHECK(!look({1,1,0}) && !look({0,2,0}) && !puppet.pick(rest,{{0,1.1f,5},{0,0,1}}));
    // In front of another part the nearer one counts, and the point is on it.
    const auto hit=look({-.58f,1.32f,0});
    CHECK(std::abs(hit.distance-(5-.1f))<2e-3f && std::abs(hit.at.z-.1f)<2e-3f);
    Figure crossed=rest;
    Arms arms(body.bones);
    const Goal over{{0,1.1f,.35f},{},1};
    arms.reach(crossed,true,{&over,1});
    crossed.settle();
    CHECK(puppet.pick(crossed,{{0,1.1f,5},{0,0,-1}}).part==Puppet::LeftHand);

    const auto run=[&](float seconds) {for (float t=0;t<seconds;t+=1/60.f) puppet.step(1/60.f);};
    const auto posed=[&] {
        auto f=rest;
        puppet.apply(f);
        f.settle();
        return f;
    };
    // At rest nothing moves. A hand follows the mouse and stays there.
    CHECK(!puppet.moving() && near(at(posed(),"Bip001_L_Hand"),at(rest,"Bip001_L_Hand"),1e-5f));
    const Vec3 way{.15f,-.2f,.1f};
    puppet.pull(Puppet::LeftHand,way);
    CHECK(puppet.moving());
    puppet.step(1/60.f);
    CHECK(length(puppet.offset(Puppet::LeftHand))<length(way)*.5f);
    run(1);
    CHECK(near(at(posed(),"Bip001_L_Hand"),at(rest,"Bip001_L_Hand")+way) && near(at(posed(),"Bip001_R_Hand"),at(rest,"Bip001_R_Hand"),1e-5f));
    // Let go, it swings past its place and comes to rest within two seconds.
    puppet.release();
    float beyond=0;
    for (int i=0;i<30;++i) {
        puppet.step(1/60.f);
        beyond=std::min(beyond,dot(puppet.offset(Puppet::LeftHand),way)/length(way));
    }
    CHECK(beyond<-.05f && beyond>-.2f && puppet.moving());
    run(2);
    CHECK(!puppet.moving() && length(puppet.offset(Puppet::LeftHand))==0);
    // The same at a low frame rate and after a stall.
    puppet.pull(Puppet::LeftHand,way);
    run(1);
    puppet.release();
    for (int i=0;i<60;++i) {
        puppet.step(i%7?1/15.f:5.f);
        CHECK(length(puppet.offset(Puppet::LeftHand))<=length(way)*1.001f);
    }
    CHECK(!puppet.moving());

    // No part goes further than it can.
    puppet.pull(Puppet::Head,{0,0,9});
    run(1);
    const auto bowed=posed();
    CHECK(length(puppet.offset(Puppet::Head))<.301f && at(bowed,"Bip001_Head").z>.12f && near(at(bowed,"Bip001_Pelvis"),at(rest,"Bip001_Pelvis"),1e-5f));
    for (const auto &[upper,lower]:{std::pair{"Bip001_Spine1","Bip001_Neck"},std::pair{"Bip001_Neck","Bip001_Head"}})
        CHECK(std::abs(length(at(bowed,lower)-at(bowed,upper))-length(at(rest,lower)-at(rest,upper)))<1e-4f);
    puppet.release();
    run(3);
    // The hips take the body along and leave the feet where they stand.
    puppet.pull(Puppet::Hips,{.05f,-.15f,.05f});
    run(1);
    const auto low=posed();
    CHECK(near(at(low,"Bip001_Pelvis"),at(rest,"Bip001_Pelvis")+Vec3{.05f,-.15f,.05f}) && near(at(low,"Bip001_Head"),at(rest,"Bip001_Head")+Vec3{.05f,-.15f,.05f}));
    CHECK(near(at(low,"Bip001_L_Foot"),at(rest,"Bip001_L_Foot")) && near(at(low,"Bip001_R_Foot"),at(rest,"Bip001_R_Foot")) &&
          at(low,"Bip001_L_Calf").z>at(rest,"Bip001_L_Calf").z+.05f);
    CHECK(std::abs(dot(low.rotation[size_t(body.find("Bip001_L_Foot"))],rest.rotation[size_t(body.find("Bip001_L_Foot"))]))>1-1e-5f);
    // A body that lacks parts has fewer to take.
    Puppet bare(std::span(body.bones).first(3));
    CHECK(!bare.pick(Figure(std::span(body.bones).first(3)),{{0,1.45f,5},{0,0,-1}}) && bare.pick(Figure(std::span(body.bones).first(3)),{{0,.9f,5},{0,0,-1}}).part==Puppet::Hips);
    std::cout<<"motion puppet checks passed\n";
}
