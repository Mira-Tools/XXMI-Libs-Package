#pragma once
// Made-up faces with shape keys of every kind, in no order and without names, and which of them show what.
#include "../../DirectX11/Mira/stage/expressions.h"
#include <cmath>
#include <functional>
#include <map>
#include <random>
#include <set>

namespace synthetic {
using namespace mira;
using math::Vec3;
struct Made {
    stage::FaceShape shape;
    std::map<std::string,std::set<std::set<int>>> right; // the keys that show an expression, any of these sets
    std::map<int,std::string> named;
};
enum Part {UpperLid,LowerLid,Lash,Iris,Brow,UpperLip,LowerLip,Inside,Chin,Cheek,Nose,Ear};
struct Dot {Vec3 at;Part part;int side;float x,y;};      // x from -1 to 1 along the part, from the nose outwards, y across it
// Where the face is, or anywhere.
struct Frame {Vec3 head{},right{},front{};};
inline Made make(unsigned seed,const Frame *frame=nullptr) {
    std::mt19937 dice(seed*977+5);
    const auto real=[&](float a,float b) {return std::uniform_real_distribution<float>(a,b)(dice);};
    const auto chance=[&](float p) {return real(0,1)<p;};
    Made m;
    const float scale=real(.8f,1.2f),mouthV=real(2.8f,4.2f),eyeV=real(8.2f,10.2f),eyeU=real(3.2f,4.1f),eyeW=real(1.5f,2.2f),eyeH=real(1.9f,3.2f),
        browV=eyeV+eyeH*.5f+real(1,2),mouthW=real(1.5f,2.4f),yaw=chance(.5f)?0:float(int(real(0,4)))*90;
    std::vector<Dot> dots;
    const auto curve=[&](float u) {return 8.5f-.055f*u*u;}; // the front of the head
    const auto add=[&](Part part,int side,float x,float y,float u,float v,float back=0) {
        dots.push_back({{u+real(-.04f,.04f),v+real(-.04f,.04f),curve(u)-back},part,side,x,y});
    };
    const int fine=int(real(8,16));
    for (const int side:{-1,1}) {
        const float s=float(side);
        for (int i=0;i<=fine;++i) {
            const float x=2*float(i)/float(fine)-1,u=s*(eyeU+x*eyeW),round=std::sqrt(std::max(0.f,1-x*x));
            for (const float y:{0.f,.5f,1.f}) {
                add(UpperLid,side,x,y,u,eyeV+eyeH*(.5f*round+.15f*y));
                add(LowerLid,side,x,y,u,eyeV-eyeH*(.5f*round+.08f*y));
            }
            add(Lash,side,x,0,u*1.01f,eyeV+eyeH*(.5f*round+.05f),-.2f);
            for (const float y:{-1.f,1.f}) add(Brow,side,x,y,s*(eyeU+.1f+x*eyeW*1.05f),browV+.5f*round*.6f+.12f*y);
        }
        for (int i=0;i<24;++i) {const float a=float(i)*.2618f,r=real(.2f,1);add(Iris,side,0,0,s*eyeU+std::cos(a)*r*eyeW*.5f,eyeV+std::sin(a)*r*eyeH*.42f,.4f);}
        for (int i=0;i<12;++i) add(Cheek,side,0,0,s*real(2.8f,5),real(mouthV+.8f,eyeV-eyeH*.8f));
        for (int i=0;i<6;++i) add(Ear,side,0,0,s*real(7,8),real(6,10),6);
    }
    for (int i=0;i<=fine;++i) {
        const float x=2*float(i)/float(fine)-1,u=x*mouthW;
        for (const float y:{0.f,.5f,1.f}) {
            add(UpperLip,0,x,y,u,mouthV+.12f*(1-x*x)+y*.5f);
            add(LowerLip,0,x,y,u,mouthV-.02f*(1-x*x)-y*.55f);
        }
        add(Inside,0,x,0,u*.8f,mouthV+real(-.3f,.3f),1);
        add(Chin,0,x,0,x*3,real(.2f,1.4f));
    }
    for (int i=0;i<8;++i) add(Nose,0,0,0,real(-.4f,.4f),real(5,6),-.6f);

    // What a key does to a dot, per part.
    using Move=std::function<Vec3(const Dot &)>;
    struct Key {std::string name;int side;Move move;};
    std::vector<Key> keys;
    const float closing=real(.85f,1.02f),lift=real(.05f,.25f);
    // The upper lid goes to a line near the lower one. Its form tells a blink from a smile.
    const auto shut=[&](float arch,float where) -> Move {
        return [=](const Dot &d) -> Vec3 {
            if (d.part!=UpperLid && d.part!=LowerLid && d.part!=Lash && d.part!=Iris && d.part!=Brow) return {};
            const float line=eyeV+eyeH*where+arch*eyeW*2*(1-d.x*d.x)-arch*eyeW;
            if (d.part==UpperLid || d.part==Lash) return {0,(line+d.y*.12f*eyeH-d.at.y)*closing,-.05f};
            if (d.part==LowerLid) return {0,(line-d.y*.08f*eyeH-d.at.y)*(arch>0?.9f:lift*2),0};
            return d.part==Brow?Vec3{0,-.06f*eyeH,0}:Vec3{};
        };
    };
    const float blinkArch=real(-.16f,-.02f),smileArch=real(.09f,.22f),blinkAt=real(-.42f,-.25f),smileAt=real(-.2f,.1f);
    const auto lids=[&](const std::string &name,Move move,bool split) {
        if (!split || chance(.4f)) keys.push_back({name,0,move});
        if (split) for (const int side:{-1,1}) keys.push_back({name+(side<0?"_L":"_R"),side,move});
    };
    const bool split=chance(.6f);
    lids("Blink",shut(blinkArch,blinkAt),split);
    lids("Smile",shut(smileArch,smileAt),split || chance(.3f));
    if (chance(.7f)) {const float by=real(.35f,.55f);keys.push_back({"Narrow",0,[=](const Dot &d) -> Vec3 {return d.part==UpperLid || d.part==Lash?Vec3{0,-by*eyeH*std::sqrt(std::max(0.f,1-d.x*d.x)),0}:Vec3{};}});}
    if (chance(.7f)) {const float by=real(.12f,.3f);keys.push_back({"Wide",0,[=](const Dot &d) -> Vec3 {const float r=std::sqrt(std::max(0.f,1-d.x*d.x));return d.part==UpperLid || d.part==Lash?Vec3{0,by*eyeH*r,0}:d.part==LowerLid?Vec3{0,-.4f*by*eyeH*r,0}:Vec3{};}});}
    for (const auto &[name,x,y]:{std::tuple{"LookUp",0.f,1.f},{"LookDown",0.f,-1.f},{"LookLeft",-1.f,0.f},{"LookRight",1.f,0.f}})
        if (chance(.8f)) keys.push_back({name,0,[=](const Dot &d) -> Vec3 {return d.part==Iris?Vec3{x*.6f,y*.5f,0}:d.part==UpperLid && y!=0?Vec3{0,y*.15f*eyeH*.5f,0}:Vec3{};}});
    if (chance(.6f)) keys.push_back({"Pupil",0,[=](const Dot &d) -> Vec3 {return d.part==Iris?(Vec3{float(d.side)*eyeU,eyeV,d.at.z}-d.at)*.5f:Vec3{};}});
    const auto brow=[&](const std::string &name,float inner,float outer,float in) {
        const Move move=[=](const Dot &d) -> Vec3 {return d.part==Brow?Vec3{-float(d.side)*in,inner+(outer-inner)*(d.x+1)*.5f,0}:Vec3{};};
        if (chance(.6f)) keys.push_back({name,0,move});
        else for (const int side:{-1,1}) keys.push_back({name+(side<0?"_L":"_R"),side,move});
    };
    brow("BrowAngry",-real(.5f,.9f),real(.05f,.4f),real(0,.3f));
    brow("BrowSad",real(.4f,.9f),-real(.1f,.5f),real(0,.2f));
    if (chance(.8f)) {const float by=real(.5f,1);brow("BrowUp",by,by*real(.85f,1.15f),0);}
    if (chance(.8f)) {const float by=real(.45f,.8f);brow("BrowDown",-by,-by*real(.85f,1.15f),0);}
    // The mouth: how far it opens, how much wider it gets, how far the corners go up, and ahead.
    const auto mouth=[&](const std::string &name,float open,float wide,float up,float out,int side=0) {
        const float jaw=real(.6f,.9f),top=real(.05f,.3f);
        keys.push_back({name,side,[=](const Dot &d) -> Vec3 {
            const float round=std::sqrt(std::max(0.f,1-d.x*d.x)),grow=d.x*mouthW*wide,ends=d.x*d.x*d.x*d.x*up;
            if (side && d.x*float(side)<0) return {};
            switch (d.part) {
            case UpperLip: return {grow,open*(1-jaw)*round+top*open*round*.3f+ends,out*round};
            case LowerLip: return {grow,-open*jaw*round+ends,out*round};
            case Inside: return {grow*.8f,-open*jaw*.4f,0};
            case Chin: return {0,-open*jaw*.7f*(1-d.x*d.x*.5f),0};
            case Cheek: return {0,-open*.05f+up*.25f,0};
            default: return {};
            }
        }});
    };
    const float a=real(1.5f,2.4f);
    mouth("A",a,real(-.08f,.06f),0,0);
    const bool vowels=chance(.85f);
    if (vowels) {
        mouth("I",a*real(.15f,.3f),real(.25f,.5f),real(0,.1f),0);
        mouth("U",a*real(.22f,.4f),-real(.35f,.6f),0,real(.1f,.4f));
        mouth("E",a*real(.4f,.6f),real(.12f,.32f),0,0);
        mouth("O",a*real(.6f,.85f),-real(.22f,.45f),0,real(0,.2f));
    }
    if (chance(.6f)) mouth("A_big",a*real(1.2f,1.5f),real(-.05f,.15f),0,0);
    mouth("MouthSmile",0,real(.05f,.25f),real(.35f,.7f),0);
    if (chance(.8f)) mouth("MouthSad",0,real(-.1f,.02f),-real(.35f,.7f),0);
    if (chance(.5f)) mouth("Smirk",0,real(.05f,.2f),real(.3f,.6f),0,1);
    if (chance(.5f)) keys.push_back({"Puff",0,[](const Dot &d) -> Vec3 {return d.part==Cheek?Vec3{float(d.side)*.4f,0,.6f}:Vec3{};}});
    if (chance(.5f)) keys.push_back({"Tongue",0,[](const Dot &d) -> Vec3 {return d.part==Inside?Vec3{0,-.3f,1.2f}:Vec3{};}});
    if (chance(.4f)) keys.push_back({"JawSide",0,[](const Dot &d) -> Vec3 {return d.part==Chin || d.part==LowerLip?Vec3{.5f,0,0}:Vec3{};}});
    if (chance(.5f)) keys.push_back({"Nose",0,[](const Dot &d) -> Vec3 {return d.part==Nose?Vec3{0,.3f,.1f}:Vec3{};}});
    if (chance(.5f)) keys.push_back({"Ears",0,[](const Dot &d) -> Vec3 {return d.part==Ear?Vec3{0,1.5f,0}:Vec3{};}});
    // Whole faces in one key, as games have them for scenes. None of them is what a motion asks for.
    const auto whole=[&](const char *name,std::vector<std::string> parts) {
        std::vector<Move> moves;
        for (const auto &part:parts) for (const auto &k:keys) if (k.name==part) moves.push_back(k.move);
        if (moves.size()==parts.size()) keys.push_back({name,0,[moves](const Dot &d) {Vec3 sum{};for (const auto &m:moves) sum=sum+m(d);return sum;}});
    };
    if (chance(.5f)) whole("FaceHappy",{"Smile","MouthSmile"});
    if (chance(.5f)) whole("FaceAngry",{"BrowAngry","Narrow","MouthSad"});
    if (chance(.5f)) whole("FaceShout",{"BrowSad","Blink","A"});
    if (chance(.3f)) whole("FaceSing",{"Blink","O"});
    // And some that do next to nothing, or the same as another one a little.
    for (int i=0;i<3;++i) if (chance(.4f)) {
        const auto &k=keys[size_t(real(0,.999f)*float(keys.size()))];
        keys.push_back({k.name+"_half",k.side,[move=k.move](const Dot &d) {return move(d)*.5f;}});
    }
    std::shuffle(keys.begin(),keys.end(),dice);

    // To the axes of the mesh, with the vertices in no order among others that no key moves.
    const auto turn=math::axis_angle({0,0,1},yaw);
    const auto place=[&](Vec3 p) {return frame?frame->right*p.x+frame->front*p.z+Vec3{0,0,p.y}:rotate(turn,Vec3{-p.x,p.z,p.y});}; // else it faces +Y with its left at +X
    m.shape.right=place({1,0,0});m.shape.front=place({0,0,1});
    m.shape.head={0,0,real(95,160)};
    if (frame) m.shape.head=frame->head;
    std::vector<uint32_t> index(dots.size()*2);
    for (size_t i=0;i<index.size();++i) index[i]=uint32_t(i);
    std::shuffle(index.begin(),index.end(),dice);
    m.shape.positions.assign(index.size(),Vec3{50,50,10});
    for (size_t i=0;i<dots.size();++i) m.shape.positions[index[i]]=m.shape.head+place(dots[i].at*scale);
    const float strength=real(.9f,1.1f);
    size_t skip=size_t(real(0,4)); // keys at the start that move nothing
    for (size_t k=0;k<128;++k) {
        m.shape.places[k]=uint32_t(m.shape.vertices.size());
        if (k<skip || k-skip>=keys.size()) continue;
        const auto &key=keys[k-skip];
        m.named[int(k)]=key.name;
        const float uneven=real(-.05f,.05f); // nobody draws both sides alike
        for (size_t i=0;i<dots.size();++i) {
            if (key.side && dots[i].side && dots[i].side!=key.side) continue;
            auto d=key.move(dots[i])*(scale*strength*(1+uneven*float(dots[i].side)));
            d=d+Vec3{real(-.01f,.01f),real(-.01f,.01f),real(-.01f,.01f)};
            if (dot(d,d)<.0004f) continue;
            m.shape.vertices.push_back(index[i]);
            m.shape.moves.push_back(place(d));
        }
    }
    const auto find=[&](const std::string &name) {for (const auto &[k,n]:m.named) if (n==name) return k;return -1;};
    const auto sets=[&](const char *expression,const std::string &name) {
        auto &to=m.right[expression];
        if (const int k=find(name);k>=0) to.insert({k});
        if (const int l=find(name+"_L"),r=find(name+"_R");l>=0 && r>=0) to.insert({l,r});
        // The same, only weaker.
        if (name.starts_with("Brow") || name.starts_with("Mouth")) if (const int k=find(name+"_half");k>=0) to.insert({k});
    };
    sets("まばたき","Blink");sets("笑い","Smile");sets("びっくり","Wide");sets("じと目","Narrow");
    sets("じと目","Blink_half"); // half closed is just that
    sets("怒り","BrowAngry");sets("困る","BrowSad");sets("上","BrowUp");sets("下","BrowDown");
    sets("あ","A");sets("あ","A_big");
    for (const auto &[expression,name]:{std::pair{"い","I"},{"う","U"},{"え","E"},{"お","O"}}) {
        sets(expression,name);
        // Said with the open mouth where there is nothing else.
        if (!vowels) {sets(expression,"A");sets(expression,"A_big");}
    }
    sets("にやり","MouthSmile");sets("口角下げ","MouthSad");
    for (const auto &[expression,name]:{std::pair{"ウィンク２","Blink_L"},{"ウィンク２右","Blink_R"},{"ウィンク","Smile_L"},{"ウィンク右","Smile_R"}}) {
        auto &to=m.right[expression];
        if (const int k=find(name);k>=0) to.insert({k});
    }
    return m;
}
// One whose vowels, eyes and brows each have a key of their own that is found for sure.
inline Made clear_face(const Frame *frame=nullptr) {
    for (unsigned seed=50000;;++seed) {
        auto made=make(seed,frame);
        const auto guesses=stage::guess_expressions(made.shape);
        const auto key=[&](const char *name) {
            for (const auto &g:guesses) if (g.expression==name && g.confidence>.8f && g.keys.size()==1) return int(g.keys[0].key);
            return -1;
        };
        if (key("い")>=0 && key("い")!=key("あ") && key("あ")>=0 && key("まばたき")>=0 && key("笑い")>=0 && key("怒り")>=0) return made;
    }
}
}
