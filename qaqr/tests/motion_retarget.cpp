// From tests/motion_retarget.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/skeleton.cpp Mira/motion/retarget.cpp Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/stage.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace mira::motion;
using mira::math::euler;
using mira::math::rotate;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(float a,float b,float e=2e-3f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=2e-3f) {return near(a.x,b.x,e) && near(a.y,b.y,e) && near(a.z,b.z,e);}
Vec3 unit(Vec3 v) {return v*(1/std::sqrt(dot(v,v)));}
void key(Vmd &m,const char *bone,Vec3 p,Quat q={0,0,0,1}) {m.bones[bone].keys.push_back({0,p,q,{}});}

// A T-pose body with other proportions. No two bones share their axes, as
// nothing may depend on how a rig orients them.
struct Body {
    std::vector<GameBone> bones;
    int add(const char *name,int parent,Vec3 at) {
        const float n=float(bones.size());
        bones.push_back({name,parent,at,euler(17*n,-31*n,53*n)});
        return int(bones.size())-1;
    }
    int find(std::string_view name) const {
        for (size_t i=0;i<bones.size();++i) if (bones[i].name==name) return int(i);
        return -1;
    }
    Body() {
        const int root=add("Root",-1,{0,0,0}),base=add("Bip001",root,{0,.9f,0});
        const int pelvis=add("Bip001_Pelvis",base,{0,.9f,0});
        const int spine=add("Bip001_Spine",pelvis,{0,1,0}),chest=add("Bip001_Spine1",spine,{0,1.15f,0});
        const int neck=add("Bip001_Neck",chest,{0,1.35f,0});
        add("Bip001_Head",neck,{0,1.42f,0});
        for (const bool left:{true,false}) {
            const float s=left?-1.f:1.f; // the left side is -X when facing +Z
            const std::string g=left?"L":"R";
            const auto own=[&](const char *n) {return "Bip001_"+g+n;};
            const int collar=add(own("_Clavicle").c_str(),chest,{.03f*s,1.33f,0});
            const int upper=add(own("_UpperArm").c_str(),collar,{.13f*s,1.32f,0});
            add(own("UpArmTwist").c_str(),upper,{.2f*s,1.32f,0});
            const int fore=add(own("_Forearm").c_str(),upper,{.36f*s,1.32f,0});
            add(own("_ForeTwist").c_str(),fore,{.42f*s,1.32f,0});
            add((g+"_ForeTwist1").c_str(),fore,{.5f*s,1.32f,0});
            const int hand=add(own("_Hand").c_str(),fore,{.58f*s,1.32f,0});
            const int finger=add(own("_Finger1").c_str(),hand,{.66f*s,1.32f,.02f});
            add(own("_Finger11").c_str(),finger,{.7f*s,1.32f,.02f});
            const int thigh=add(own("_Thigh").c_str(),pelvis,{.09f*s,.86f,0});
            const int calf=add(own("_Calf").c_str(),thigh,{.09f*s,.42f,.01f});
            const int foot=add(own("_Foot").c_str(),calf,{.09f*s,.08f,-.02f});
            add(own("_Toe0").c_str(),foot,{.09f*s,.02f,.1f});
        }
    }
    // Root space after the placements, everything else in its bind pose.
    std::vector<Vec3> at;
    std::vector<Quat> turn;
    void pose(const std::vector<Placement> &placed) {
        at.resize(bones.size());turn.resize(bones.size());
        const auto inverse=[](Quat q) {return Quat{-q.x,-q.y,-q.z,q.w};};
        for (size_t i=0;i<bones.size();++i) {
            const auto &b=bones[i];
            const bool top=b.parent<0;
            const auto &p=bones[top?0:size_t(b.parent)];
            auto local=top?b.position:rotate(inverse(p.rotation),b.position-p.position);
            auto own=top?b.rotation:inverse(p.rotation)*b.rotation;
            for (const auto &q:placed) if (q.bone==int(i)) {own=q.rotation;if (q.move) local=q.position;}
            at[i]=top?local:at[size_t(b.parent)]+rotate(turn[size_t(b.parent)],local);
            turn[i]=top?own:normalize(turn[size_t(b.parent)]*own);
        }
    }
    Vec3 operator[](std::string_view name) const {return at[size_t(find(name))];}
    // The turn of a bone against its bind pose, applied to a direction.
    Vec3 turned(std::string_view name,Vec3 v) const {
        const auto i=size_t(find(name));
        const auto q=bones[i].rotation;
        return rotate(turn[i],rotate(Quat{-q.x,-q.y,-q.z,q.w},v));
    }
};
}

int main() {
    const auto source=standard_skeleton();
    Body body;
    Retarget map(source,body.bones);
    CHECK(near(map.scale(),.78f/source.leg(),.003f));
    std::vector<Placement> placed;
    Pose p;
    const auto play=[&](const Vmd &m) {Solver(source,m).evaluate(0,p);map.apply(p,placed);body.pose(placed);};
    const auto rest=[&](const char *a,const char *b) {
        return unit(to_game(source.bones[size_t(source.find(b))].rest-source.bones[size_t(source.find(a))].rest));
    };

    // The game animates the bones above the pelvis. They go back to the bind
    // pose, and nothing else does.
    play({});
    size_t written{};
    for (const auto &q:placed) if (q.bone==body.find("Bip001")) {
        ++written;
        CHECK(q.move && near(q.position,{0,.9f,0}));
    } else CHECK(q.bone!=body.find("Root"));
    CHECK(written==1);

    // At rest the T-pose arms take the slope of the source, feet and hips
    // stay, and the limbs keep their own lengths.
    play({});
    CHECK(near(unit(body["Bip001_L_Forearm"]-body["Bip001_L_UpperArm"]),rest("左腕","左ひじ")));
    CHECK(near(unit(body["Bip001_R_Hand"]-body["Bip001_R_Forearm"]),rest("右ひじ","右手首")));
    CHECK(body["Bip001_L_Hand"].x<0 && body["Bip001_R_Hand"].x>0);
    CHECK(near(body["Bip001_L_Foot"],{-.09f,.08f,-.02f}) && near(body["Bip001_Pelvis"],{0,.9f,0}));
    const auto arm=body["Bip001_L_Forearm"]-body["Bip001_L_UpperArm"];
    CHECK(near(dot(arm,arm),.23f*.23f));
    CHECK(near(body.turned("Bip001_Head",{0,0,1}),{0,0,1}) && near(body.turned("Bip001_L_Foot",{0,0,1}),{0,0,1}));

    // Turning the source to its left turns the character to its own left.
    Vmd left;
    key(left,"上半身",{},euler(0,-90,0));
    play(left);
    const auto facing=to_game(rotate(euler(0,-90,0),{0,0,-1}));
    CHECK(near(body.turned("Bip001_Head",{0,0,1}),facing) && near(body.turned("Bip001_Spine1",{0,0,1}),facing));
    CHECK(near(body.turned("Bip001_Pelvis",{0,0,1}),{0,0,1}));

    // A squat lowers the hips by the scaled amount. The feet stay planted
    // and the knees come forward.
    Vmd squat;
    key(squat,"センター",{0,-3,0});
    play(squat);
    CHECK(near(body["Bip001_Pelvis"].y,.9f-3*map.scale()));
    for (const char *side:{"L","R"}) {
        const std::string g=std::string("Bip001_")+side;
        CHECK(near(body[g+"_Foot"].y,.08f,.004f) && near(body[g+"_Foot"].z,-.02f,.004f));
        CHECK(body[g+"_Calf"].z>body[g+"_Thigh"].z+.05f);
        // The toe chain fixes where the foot points. Its small roll follows
        // the leg, as in the source.
        const auto up=body.turned(g+"_Foot",{0,1,0}),ankle=to_game(rotate(p.rotation[size_t(source.find(side[0]=='L'?"左足首":"右足首"))],{0,1,0}));
        CHECK(near(up,ankle) && up.y>.999f);
    }
    // A step carries the foot by the scaled distance.
    Vmd step;
    key(step,"左足ＩＫ",{0,2,-3});
    play(step);
    CHECK(near(body["Bip001_L_Foot"],{-.09f,.08f+2*map.scale(),-.02f+3*map.scale()},.004f));
    CHECK(near(body["Bip001_R_Foot"],{.09f,.08f,-.02f},.004f));
    // Near its full length the leg keeps the knee in front, however little it bends.
    Vmd stretch;
    for (int f=0;f<=100;++f) stretch.bones["センター"].keys.push_back({uint32_t(f),{0,-.4f*float(f)/100,0},euler(0,2*std::sin(float(f)),0),{}});
    for (int f=0;f<=100;++f) {
        Solver(source,stretch).evaluate(f,p);
        map.apply(p,placed);
        body.pose(placed);
        for (const std::string g:{"Bip001_L","Bip001_R"}) CHECK(body.turned(g+"_Thigh",{0,0,1}).z>.9f);
    }
    play(step);


    // A stage beside the root carries the whole performance along.
    const auto foot=body["Bip001_L_Foot"],top=body["Bip001_Head"];
    const Transform stage{{2,.5f,-1},euler(0,70,0)};
    map.apply(p,placed,stage);
    body.pose(placed);
    CHECK(near(body["Bip001_L_Foot"],stage.position+rotate(stage.rotation,foot)) &&
          near(body["Bip001_Head"],stage.position+rotate(stage.rotation,top)));
    CHECK(near(body.turned("Bip001_Head",{0,0,1}),rotate(stage.rotation,{0,0,1})));

    // Turning the wrist about the forearm spreads along the twist bones.
    Vmd roll;
    const auto line=unit(source.bones[size_t(source.find("左手首"))].rest-source.bones[size_t(source.find("左ひじ"))].rest);
    key(roll,"左手首",{},mira::math::axis_angle(line,60));
    play(roll);
    const auto along=unit(body["Bip001_L_Hand"]-body["Bip001_L_Forearm"]);
    const auto angle=[&](const char *bone) {
        const auto a=body.turned("Bip001_L_Forearm",{0,0,1}),b=body.turned(bone,{0,0,1});
        return std::atan2(dot(cross(a,b),along),dot(a,b))*180/3.14159265f;
    };
    CHECK(near(std::abs(angle("Bip001_L_ForeTwist")),20,.2f) && near(std::abs(angle("L_ForeTwist1")),40,.2f));
    CHECK(near(std::abs(angle("Bip001_L_Hand")),60,.2f) && angle("L_ForeTwist1")*angle("Bip001_L_Hand")>0);
    CHECK(near(body.turned("Bip001_LUpArmTwist",{0,0,1}),body.turned("Bip001_L_UpperArm",{0,0,1})));

    // The usual camera stands in front of the character, looks back at it
    // and follows the place and turn of the performance.
    CameraSample view{-45,{0,10,0},{0,0,0},30};
    const Place place{{100,5,50},euler(0,90,0)};
    const auto shot=to_world(view,place,{.1f,.1f,.1f});
    CHECK(near(shot.position,{104.5f,6,50}) && near(rotate(shot.rotation,{0,0,1}),{-1,0,0}) && shot.fov==30);
    // A positive stored pitch looks up from below, a positive yaw moves
    // the camera towards the character's left.
    view.angles={.5f,0,0};
    const auto low=to_world(view,{},{.1f,.1f,.1f});
    CHECK(low.position.y<1-1.5f && rotate(low.rotation,{0,0,1}).y>.4f);
    CHECK(near(unit(Vec3{0,1,0}-low.position),rotate(low.rotation,{0,0,1})));
    view.angles={0,.5f,0};
    const auto aside=to_world(view,{},{.1f,.1f,.1f});
    CHECK(aside.position.x<-2 && near(unit(Vec3{0,1,0}-aside.position),rotate(aside.rotation,{0,0,1})));

    // Solving alone leaves the same pose as the list of placements.
    map.apply(p,placed,stage);
    body.pose(placed);
    map.solve(p,stage);
    for (size_t i=0;i<body.bones.size();++i) CHECK(near(map.positions()[i],body.at[i]) && std::abs(dot(map.rotations()[i],body.turn[i]))>.99999f);

    // The stage and its dancers, moved by the user.
    const Place ground{{10,2,-5},euler(0,90,0)};
    const auto shifted=moved(ground,{1,.5f,2,90});
    // Forward is +X here, so the right is -Z.
    CHECK(near(shifted.position,{12,2.5f,-6}) && near(rotate(shifted.rotation,{0,0,1}),{0,0,-1}));
    const Place member{{10,2,-6},euler(0,100,0)};
    const auto carried=moved(member,ground,shifted,{});
    const auto relative=[](const Place &a,const Place &b) {return rotate(Quat{-a.rotation.x,-a.rotation.y,-a.rotation.z,a.rotation.w},b.position-a.position);};
    CHECK(near(relative(shifted,carried),relative(ground,member)) && near(rotate(carried.rotation,{0,0,1}),rotate(euler(0,190,0),{0,0,1})));
    const auto own=moved(member,ground,ground,{0,0,1,-10});
    CHECK(near(own.position,{11,2,-6}) && near(rotate(own.rotation,{0,0,1}),rotate(euler(0,90,0),{0,0,1})));
    CHECK(near(moved(member,ground,ground,{}).position,member.position));
    CHECK(within({9,-9,NAN,270})==(Spot{spotRange,-spotHeight,0,-90}));
    // A jump takes a moment, and then it is exact.
    Place walking=ground;
    approach(walking,shifted,.1f);
    CHECK(near(std::sqrt(dot(walking.position-ground.position,walking.position-ground.position)),1.2f));
    for (int i=0;i<5;++i) approach(walking,shifted,.1f);
    CHECK(walking.position.x==shifted.position.x && walking.rotation.w==shifted.rotation.w);

    // A walk with longer and shorter steps. What stands in the motion stands on the floor, and the legs get there.
    {
        Vmd walk;
        const auto key_at=[&](const char *bone,uint32_t frame,Vec3 p) {walk.bones[bone].keys.push_back({frame,p,{0,0,0,1},{}});};
        for (uint32_t step=0;step<4;++step) { // the right one first, each past the other
            const float from=step<2?0:-8*float(step-1),to=-8*float(step+1);
            const char *const moves=step%2?"左足ＩＫ":"右足ＩＫ";
            key_at(moves,step*20,{0,0,from});
            key_at(moves,step*20+10,{0,1.5f,(from+to)/2});
            key_at(moves,step*20+20,{0,0,to});
        }
        for (uint32_t step=0;step<=4;++step) key_at("センター",step*20,{0,-2.2f,step?-8*float(step)+4:0});
        const Solver solver(source,walk);
        const int left=body.find("Bip001_L_Foot"),right=body.find("Bip001_R_Foot"),hips=body.find("Bip001_Pelvis");
        for (const float stride:{1.f,0.f,.6f,1.3f,1.7f,2.f}) {
            Vec3 stood[2],first{},last{};
            float slip=0,miss=0,low=1;
            for (int f=0;f<=800;++f) {
                solver.evaluate(f/10.,p);
                map.solve(p,{},stride);
                const Vec3 feet[2]={map.positions()[size_t(left)],map.positions()[size_t(right)]};
                const int standing=f/200%2;
                if (f%200==0) stood[standing]=feet[standing];
                if (f<800) slip=std::max(slip,std::sqrt(dot(feet[standing]-stood[standing],feet[standing]-stood[standing])));
                for (const int k:{0,1}) {
                    const int ankle=source.find(k?"右足首":"左足首");
                    auto way=to_game(p.position[size_t(ankle)]-source.bones[size_t(ankle)].rest)*map.scale();
                    const auto goal=body.bones[size_t(k?right:left)].position+Vec3{way.x*stride,way.y,way.z*stride};
                    miss=std::max(miss,std::sqrt(dot(feet[k]-goal,feet[k]-goal)));
                }
                const auto hip=map.positions()[size_t(hips)];
                low=std::min(low,hip.y);
                if (!f) first=hip;
                last=hip;
            }
            const float far=last.z-first.z;
            std::cout<<"stride "<<stride<<": walks "<<far<<" m, a standing foot slips by "<<slip*100<<" cm, feet off by "<<miss*100<<" cm, hips down to "<<low<<" m\n";
            CHECK(slip<(stride>1.9f?.06f:.004f) && miss<(stride>1.9f?.06f:.004f) && near(far,28*map.scale()*stride,.01f) && low>.55f);
        }
        // Nothing else changes for a body on the spot.
        play({});
        const std::vector<Vec3> before(map.positions().begin(),map.positions().end());
        Solver(source,Vmd{}).evaluate(0,p);
        map.solve(p,{},1.6f);
        for (size_t i=0;i<before.size();++i) CHECK(near(map.positions()[i],before[i],1e-4f));
    }

    // Missing bones are refused before anything is written.
    auto broken=body.bones;
    broken[size_t(body.find("Bip001_L_Calf"))].name="Other";
    bool refused{};
    try {Retarget(source,broken);} catch (const std::runtime_error &) {refused=true;}
    CHECK(refused);
    refused=false;
    auto turned=body.bones;
    for (auto &b:turned) b.position=to_game(b.position);
    try {Retarget(source,turned);} catch (const std::runtime_error &) {refused=true;}
    CHECK(refused);
    std::cout<<"motion retarget checks passed\n";
}
