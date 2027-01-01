// From tests/motion_contact.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/contact.cpp Mira/motion/retarget.cpp Mira/motion/skeleton.cpp Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/contact.h"
#include <cmath>
#include <iostream>

using namespace mira::motion;
using namespace mira::math;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
float length(Vec3 v) {return std::sqrt(dot(v,v));}
bool near(float a,float b,float e=1e-3f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=1e-3f) {return length(a-b)<e;}
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}

// A trunk and two arms in a T-pose, bent a little. No two bones share axes.
struct Body {
    std::vector<GameBone> bones;
    int chest{},upper[2]{},fore[2]{},twist[2]{},hand[2]{},finger[2]{};
    int add(std::string name,int parent,Vec3 at) {
        const float n=float(bones.size());
        bones.push_back({std::move(name),parent,at,euler(17*n,-31*n,53*n)});
        return int(bones.size())-1;
    }
    Body() {
        const int root=add("Root",-1,{});
        chest=add("Bip001_Spine1",root,{0,1.2f,0});
        for (int i=0;i<2;++i) {
            const float s=i?1.f:-1.f;
            const std::string g=i?"Bip001_R_":"Bip001_L_";
            const int collar=add(g+"Clavicle",chest,{.03f*s,1.35f,0});
            upper[i]=add(g+"UpperArm",collar,{.14f*s,1.35f,0});
            add(g+"UpArmTwist",upper[i],{.2f*s,1.35f,0});
            fore[i]=add(g+"Forearm",upper[i],{.39f*s,1.35f,-.02f});
            twist[i]=add(g+"ForeTwist",fore[i],{.5f*s,1.35f,-.01f});
            hand[i]=add(g+"Hand",fore[i],{.62f*s,1.35f,0});
            finger[i]=add(g+"Finger1",hand[i],{.7f*s,1.35f,.01f});
        }
    }
};
}

int main() {
    Body body;
    Figure rest(body.bones);
    for (size_t i=0;i<body.bones.size();++i)
        CHECK(near(rest.position[i],body.bones[i].position) && std::abs(dot(rest.rotation[i],normalize(body.bones[i].rotation)))>1-1e-5f);
    const auto at=[](const Figure &f,int bone) {return f.position[size_t(bone)];};
    const float a=length(body.bones[size_t(body.fore[0])].position-body.bones[size_t(body.upper[0])].position);
    const float b=length(body.bones[size_t(body.hand[0])].position-body.bones[size_t(body.fore[0])].position);

    // Within reach the hand lands on the goal, on both sides, and no bone
    // changes its length. The other arm and the trunk stay.
    const Vec3 goals[]{{-.1f,1.2f,.3f},{-.3f,1.7f,.1f},{-.2f,.95f,-.1f},{-.5f,1.2f,.2f},{.1f,1.3f,.25f}};
    for (const auto &g:goals) for (const bool left:{true,false}) {
        auto f=rest;
        Arms arms(body.bones);
        const int i=left?0:1;
        const Vec3 goal{left?g.x:-g.x,g.y,g.z};
        const Arms::Goal to{goal,{},1};
        CHECK(arms.reach(f,left,{&to,1})<1e-4f);
        f.settle();
        CHECK(near(at(f,body.hand[i]),goal) && near(at(f,body.hand[1-i]),at(rest,body.hand[1-i])) && near(at(f,body.chest),at(rest,body.chest)));
        CHECK(near(length(at(f,body.fore[i])-at(f,body.upper[i])),a) && near(length(at(f,body.hand[i])-at(f,body.fore[i])),b));
        CHECK(near(length(at(f,body.finger[i])-at(f,body.hand[i])),length(at(rest,body.finger[i])-at(rest,body.hand[i]))));
        // The hand keeps its bend against the forearm.
        const auto bend=[&](const Figure &p) {return inverse(p.rotation[size_t(body.fore[i])])*p.rotation[size_t(body.hand[i])];};
        CHECK(std::abs(dot(bend(f),bend(rest)))>1-1e-5f);
        // The elbow stays on the side where the motion has it, behind.
        const auto shoulder=at(f,body.upper[i]),line=goal-shoulder,out=at(f,body.fore[i])-shoulder;
        const auto across=out-line*(dot(out,line)/dot(line,line));
        const auto before=rotate(from_to(at(rest,body.hand[i])-at(rest,body.upper[i]),line),at(rest,body.fore[i])-at(rest,body.upper[i]));
        CHECK(length(across)>.01f && dot(across,before)>0);
    }

    // Out of reach the arm points at the goal without getting longer. Right at
    // the shoulder it folds as far as its bones allow.
    {
        auto f=rest;
        Arms arms(body.bones);
        const Vec3 far{-3,2,1};
        const Arms::Goal to{far,{},1};
        const auto shoulder=at(rest,body.upper[0]);
        const float missing=arms.reach(f,true,{&to,1});
        f.settle();
        const auto line=at(f,body.hand[0])-shoulder;
        CHECK(near(length(line),a+b) && length(line)<=a+b && near(missing,length(far-shoulder)-(a+b)));
        CHECK(dot(line,far-shoulder)/(length(line)*length(far-shoulder))>1-1e-5f);
        f=rest;
        const Arms::Goal close{shoulder+Vec3{0,0,.001f},{},1};
        arms.reach(f,true,{&close,1});
        f.settle();
        CHECK(near(length(at(f,body.hand[0])-shoulder),std::abs(a-b),2e-3f) && std::isfinite(at(f,body.fore[0]).x));
        // A goal in the joint itself has no direction. Nothing moves.
        f=rest;
        const Arms::Goal none{shoulder,{},1};
        CHECK(arms.reach(f,true,{&none,1})==0);
        f.settle();
        CHECK(near(at(f,body.hand[0]),at(rest,body.hand[0])));
    }

    // A straight arm keeps the side that its elbow had last, so it does not
    // jump while the arm passes through the straight pose.
    {
        Arms arms(body.bones);
        Vec3 last{};
        for (int i=-20;i<=20;++i) {
            auto f=rest;
            // The elbow moves through the line between shoulder and wrist.
            const auto shoulder=at(rest,body.upper[0]);
            f.local[size_t(body.hand[0])].position=f.local[size_t(body.hand[0])].position*(1+.0001f*float(i));
            f.turn(body.fore[0],axis_angle({0,1,0},4.7f+.1f*float(i))*rest.rotation[size_t(body.fore[0])]);
            f.settle();
            const Arms::Goal to{shoulder+Vec3{-.2f,-.1f,.3f},{},1};
            arms.reach(f,true,{&to,1});
            f.settle();
            const auto elbow=at(f,body.fore[0]);
            CHECK(near(at(f,body.hand[0]),to.at,2e-3f));
            if (i>-20 && i<0) CHECK(length(elbow-last)<.03f);
            last=elbow;
        }
        // Without any history the elbow goes down and back.
        Body stretched;
        for (int i=0;i<2;++i) stretched.bones[size_t(stretched.fore[i])].position.z=0;
        Figure f(stretched.bones);
        Arms fresh(stretched.bones);
        const auto shoulder=at(f,body.upper[1]);
        const Arms::Goal to{shoulder+Vec3{.3f,0,0},{},1};
        CHECK(fresh.reach(f,false,{&to,1})<1e-4f);
        f.settle();
        CHECK(at(f,body.fore[1]).z<shoulder.z-.05f && at(f,body.fore[1]).y<shoulder.y-.05f);
    }

    // Weights: none leaves the arm alone, half goes half way, and two hands
    // that share the way meet in the middle.
    {
        auto f=rest;
        Arms arms(body.bones);
        const auto left=at(rest,body.hand[0]),right=at(rest,body.hand[1]);
        Arms::Goal off{{0,1,0},{},0};
        CHECK(arms.reach(f,true,{&off,1})==0 && near(at(f,body.hand[0]),left,1e-6f));
        const Vec3 palm{-.3f,1.2f,.3f};
        Arms::Goal half{palm,{},.5f};
        arms.reach(f,true,{&half,1});
        f.settle();
        CHECK(near(at(f,body.hand[0]),(left+palm)*.5f));
        // Two goals of full weight share the hand.
        f=rest;
        const Arms::Goal both[]{{{-.2f,1.2f,.3f},{},1},{{-.4f,1.2f,.3f},{},1}};
        arms.reach(f,true,both);
        f.settle();
        CHECK(near(at(f,body.hand[0]),{-.3f,1.2f,.3f}));
        // Both hands bent forward first, so that they can meet.
        f=rest;
        const Arms::Goal front[]{{{-.15f,1.2f,.35f},{},1},{{.15f,1.2f,.35f},{},1}};
        arms.reach(f,true,{&front[0],1});
        arms.reach(f,false,{&front[1],1});
        f.settle();
        const auto l=at(f,body.hand[0]),r=at(f,body.hand[1]);
        const Arms::Goal meet[]{{r,{},.5f},{l,{},.5f}};
        arms.reach(f,true,{&meet[0],1});
        arms.reach(f,false,{&meet[1],1});
        f.settle();
        CHECK(near(at(f,body.hand[0]),at(f,body.hand[1])) && near(at(f,body.hand[0]),(l+r)*.5f));
    }

    // A turned hand takes the goal's rotation, in part for a part of the way.
    {
        Arms arms(body.bones);
        const auto want=euler(30,40,50);
        auto f=rest;
        Arms::Goal to{{-.2f,1.2f,.3f},want,1,true};
        arms.reach(f,true,{&to,1});
        CHECK(std::abs(dot(f.rotation[size_t(body.hand[0])],want))>1-1e-5f);
        f.settle();
        CHECK(near(at(f,body.hand[0]),to.at));
        f=rest;
        to.weight=.5f;
        arms.reach(f,true,{&to,1});
        const float half=std::abs(dot(f.rotation[size_t(body.hand[0])],want));
        CHECK(half<1-1e-4f);
    }

    // The twist bone of the forearm takes half of what the hand turns about
    // it, and nothing when the arm moves as a whole.
    {
        Twists twists(body.bones);
        auto f=rest;
        Arms arms(body.bones);
        const auto against=[&](const Figure &p,int bone) {return normalize(inverse(p.rotation[size_t(body.fore[0])])*p.rotation[size_t(bone)]);};
        const auto along=at(rest,body.hand[0])-at(rest,body.fore[0]);
        const auto axis=rotate(inverse(rest.rotation[size_t(body.fore[0])]),along*(1/length(along)));
        const auto lead=[&](Quat hand,bool turns) {
            const Arms::Goal to{{-.2f,1.2f,.3f},hand,1,turns};
            f=rest;
            twists.note(f);
            arms.reach(f,true,{&to,1});
            f.settle();
            twists.follow(f);
            f.settle();
        };
        lead({},false);
        CHECK(std::abs(dot(against(f,body.twist[0]),against(rest,body.twist[0])))>1-1e-5f);
        const auto plain=f;
        lead(plain.rotation[size_t(body.fore[0])]*axis_angle(axis,80)*against(rest,body.hand[0]),true);
        const auto half=normalize(axis_angle(axis,40)*against(rest,body.twist[0]));
        CHECK(std::abs(dot(against(f,body.twist[0]),half))>1-1e-5f && near(at(f,body.hand[0]),{-.2f,1.2f,.3f}));
    }

    // A body without arms, or with a bone in between, is left alone.
    {
        auto bones=body.bones;
        bones[size_t(body.hand[0])].parent=body.upper[0];
        Arms arms(bones);
        CHECK(!arms.has(true) && arms.has(false));
        Figure f(bones);
        const Arms::Goal to{{0,1,0},{},1};
        CHECK(arms.reach(f,true,{&to,1})==0);
        CHECK(!Arms().has(true) && Figure().empty());
    }

    // Time: nothing outside, eased at both ends, whole in between.
    Contact c;
    c.from=2;
    c.until=5;
    c.in=1;
    c.out=.5f;
    c.weight=.8f;
    CHECK(c.strength(1.9)==0 && c.strength(2)==0 && near(c.strength(2.5),.4f) && near(c.strength(3.5),.8f) && near(c.strength(4.75),.4f) &&
          near(c.strength(5),0) && c.strength(5.1)==0);
    c.in=c.out=0;
    CHECK(near(c.strength(2),.8f) && near(c.strength(5),.8f));
    Contact always;
    CHECK(near(always.strength(1000),1) && near(always.strength(0),0));
    std::cout<<"motion contact checks passed\n";
}
