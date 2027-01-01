// From tests/motion_skeleton.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/skeleton.cpp Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/skeleton.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace mira::motion;
using mira::math::euler;
using mira::math::rotate;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(float a,float b,float e=1e-3f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=1e-3f) {return near(a.x,b.x,e) && near(a.y,b.y,e) && near(a.z,b.z,e);}
void key(Vmd &m,const char *bone,uint32_t frame,Vec3 p,Quat q={0,0,0,1}) {
    m.bones[bone].keys.push_back({frame,p,q,{}});
}
bool rejects(Skeleton s) {
    try {s.settle();} catch (const std::runtime_error &) {return true;}
    return false;
}
}

int main() {
    CHECK(near(rotate(from_to({1,0,0},{0,2,0}),{1,0,0}),{0,1,0}));
    CHECK(near(rotate(from_to({0,3,0},{0,-1,0}),{0,1,0}),{0,-1,0}));
    CHECK(from_to({0,0,0},{1,0,0}).w==1);

    const auto rig=standard_skeleton();
    CHECK(rig.bones.size()==rig.order().size() && rig.chains.size()==4 && rig.leg()>9 && rig.leg()<11);
    const auto of=[&](const char *name) {return size_t(rig.find(name));};
    Pose p;
    // At rest every bone stays where it is, legs included.
    Vmd still;
    Solver(rig,still).evaluate(0,p);
    for (size_t i=0;i<rig.bones.size();++i) CHECK(near(p.position[i],rig.bones[i].rest,.02f));

    // Parents carry children. Unknown tracks are reported.
    Vmd turn;
    key(turn,"上半身",0,{},euler(0,90,0));
    key(turn,"別の骨",0,{});
    const Solver body(rig,turn);
    CHECK(body.unused.size()==1 && body.unused[0]=="別の骨");
    body.evaluate(0,p);
    const auto chest=rig.bones[of("上半身")].rest,head=rig.bones[of("頭")].rest;
    CHECK(near(p.position[of("頭")],chest+rotate(euler(0,90,0),head-chest)));
    CHECK(near(p.position[of("左足")],rig.bones[of("左足")].rest));

    // Lowering the centre bends both knees backwards, feet in place. The
    // copies that carry the mesh follow the solved leg.
    Vmd squat;
    key(squat,"センター",0,{0,-3,0});
    Solver(rig,squat).evaluate(0,p);
    for (const char *side:{"左","右"}) {
        const std::string s=side;
        const auto at=[&](const char *name) {return size_t(rig.find(s+name));};
        CHECK(near(p.position[at("足首")],rig.bones[at("足首")].rest,.01f));
        // The model faces -Z, so the knee moves towards -Z.
        CHECK(p.position[at("ひざ")].z<p.position[at("足")].z-1);
        const auto bend=p.own[at("ひざ")];
        CHECK(2*std::atan2(bend.x,bend.w)<-.5f && near(bend.y,0) && near(bend.z,0));
        CHECK(near(p.position[at("ひざD")],p.position[at("ひざ")],.01f));
        CHECK(near(p.position[at("足首D")],p.position[at("足首")],.01f));
        CHECK(near(p.position[at("つま先")],rig.bones[at("つま先")].rest,.02f));
    }

    // Every reachable goal is met exactly and one out of reach straightens
    // the leg towards it. Small goal steps never make the knee jump.
    Vmd step;
    key(step,"左足ＩＫ",0,{0,0,0});
    key(step,"左足ＩＫ",100,{1.5f,4,-4});
    const Solver walk(rig,step);
    Vec3 last{};
    for (int f=0;f<=100;++f) {
        walk.evaluate(f,p);
        CHECK(near(p.position[of("左足首")],p.position[of("左足ＩＫ")],.01f));
        const auto knee=p.position[of("左ひざ")];
        if (f>1) {const auto d=knee-last;CHECK(dot(d,d)<.25f);}
        last=knee;
    }
    Vmd reach;
    key(reach,"左足ＩＫ",0,{20,0,0});
    Solver(rig,reach).evaluate(0,p);
    const auto hip=p.position[of("左足")],goal=p.position[of("左足ＩＫ")]-hip,foot=p.position[of("左足首")]-hip;
    CHECK(near(dot(goal,foot)/std::sqrt(dot(goal,goal)*dot(foot,foot)),1) && std::sqrt(dot(foot,foot))>rig.leg()-.05f);

    // A chain switched off leaves the leg to its own keys.
    Vmd loose=squat;
    loose.ik["左足ＩＫ"].keys={{0,false}};
    Solver(rig,loose).evaluate(0,p);
    CHECK(near(p.position[of("左足首")].y,rig.bones[of("左足首")].rest.y-3));
    CHECK(near(p.position[of("右足首")],rig.bones[of("右足首")].rest,.01f));

    // The parent shoulder moves the shoulder, and the arm keeps its angle.
    Vmd shrug;
    key(shrug,"左肩P",0,{},euler(0,0,30));
    Solver(rig,shrug).evaluate(0,p);
    CHECK(near(rotate(p.rotation[of("左腕")],{1,0,0}),{1,0,0}));
    CHECK(!near(p.position[of("左腕")],rig.bones[of("左腕")].rest,.1f));

    // The waist turns the trunk. Legs without IK keep their direction.
    CHECK(rig.find("上半身２")==rig.find("上半身2") && rig.find("左足IK")==rig.find("左足ＩＫ") &&
          rig.find("右腕捩れ")==rig.find("右腕捩") && rig.find("上半身9")<0);
    Vmd waist;
    key(waist,"腰",0,{},euler(0,40,0));
    waist.ik["左足ＩＫ"].keys={{0,false}};
    Solver(rig,waist).evaluate(0,p);
    CHECK(near(rotate(p.rotation[of("頭")],{0,0,-1}),rotate(euler(0,40,0),{0,0,-1})));
    CHECK(near(rotate(p.rotation[of("左足")],{0,0,-1}),{0,0,-1}));

    // A copy of the leg turns on top of what it inherits from the leg.
    Vmd both;
    key(both,"左足",0,{},euler(40,0,0));
    key(both,"左足D",0,{},euler(0,0,20));
    both.ik["左足ＩＫ"].keys={{0,false}};
    Solver(rig,both).evaluate(0,p);
    CHECK(near(rotate(p.rotation[of("左足D")],{0,-1,0}),rotate(euler(0,0,20),rotate(euler(40,0,0),{0,-1,0}))));

    // Keys on the legs and none for IK: the legs follow their own keys. One
    // key on the goal, or on the bone that carries it, means IK.
    Vmd captured;
    key(captured,"左足",0,{},euler(-60,0,0));
    Solver(rig,captured).evaluate(0,p);
    CHECK(!near(p.position[of("左足首")],rig.bones[of("左足首")].rest,1));
    CHECK(near(p.position[of("右足首")],rig.bones[of("右足首")].rest,.02f));
    key(captured,"左足IK親",0,{});
    Solver(rig,captured).evaluate(0,p);
    CHECK(near(p.position[of("左足首")],rig.bones[of("左足首")].rest,.02f));
    CHECK(rig.find("左人差指１")==rig.find("左人指１") && rig.find("左人差指１")>=0);

    Skeleton loop;
    loop.bones={{"a",1},{"b",0}};
    CHECK(rejects(loop));
    loop.bones={{"a",7}};
    CHECK(rejects(loop));
    loop.bones={{"a"}};
    loop.chains={{0,3,{{0}}}};
    CHECK(rejects(loop));
    std::cout<<"motion skeleton checks passed\n";
}
