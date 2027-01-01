// From tests/motion_pmx.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/pmx.cpp Mira/motion/skeleton.cpp Mira/motion/vmd.cpp Mira/motion/library.cpp Mira/motion/performance.cpp Mira/motion/retarget.cpp Mira/motion/contact.cpp
#include "../../DirectX11/Mira/motion/performance.h"
#include "../../DirectX11/Mira/motion/pmx.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace mira::motion;
using mira::math::euler;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(float a,float b,float e=1e-4f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=1e-4f) {return near(a.x,b.x,e) && near(a.y,b.y,e) && near(a.z,b.z,e);}
bool near(Quat a,Quat b) {return std::abs(dot(a,b))>1-1e-6f;}
void key(Vmd &m,const char *bone,Vec3 p,Quat q={0,0,0,1}) {m.bones[bone].keys.push_back({0,p,q,{}});}

// Writes the smallest model that shows every record before the bones once.
struct Writer {
    std::vector<std::byte> bytes;
    bool utf8{};
    uint8_t size=2;
    template<class T> void put(T v) {
        const auto at=reinterpret_cast<const std::byte *>(&v);
        bytes.insert(bytes.end(),at,at+sizeof v);
    }
    void zeros(size_t n) {bytes.resize(bytes.size()+n);}
    void index(int v) {
        if (size==1) put(int8_t(v));
        else if (size==2) put(int16_t(v));
        else put(int32_t(v));
    }
    void text(const std::string &s) {
        if (utf8) {
            put(int32_t(s.size()));
            for (const char c:s) put(c);
            return;
        }
        const auto wide=std::filesystem::path(std::u8string(s.begin(),s.end())).wstring();
        put(int32_t(wide.size()*2));
        for (const auto c:wide) put(c);
    }
    void head(int uv) {
        for (const char c:{'P','M','X',' '}) put(c);
        put(2.0f);
        for (const int v:{8,utf8?1:0,uv,4,1,1,int(size),2,1}) put(uint8_t(v));
        for (const char *t:{"模型","model","",""}) text(t);
        put(int32_t(5));
        for (const uint8_t kind:{0,1,2,3,4}) {
            zeros(32+16*size_t(uv));
            put(kind);
            const size_t weights[]={size_t(size),2u*size+4,4u*size+16,2u*size+40,4u*size+16};
            zeros(weights[kind]+4);
        }
        put(int32_t(3));zeros(12);          // one face
        put(int32_t(1));text("肌.png");
        put(int32_t(2));
        for (const uint8_t shared:{0,1}) {
            text("材質");text("");
            zeros(65+2+1);
            put(shared);zeros(1);
            text("メモ");put(int32_t(3));
        }
    }
    void skeleton(const Skeleton &s) {
        put(int32_t(s.bones.size()));
        for (size_t i=0;i<s.bones.size();++i) {
            const auto &b=s.bones[i];
            const Chain *chain{};
            for (const auto &c:s.chains) if (size_t(c.goal)==i) chain=&c;
            const bool points=i%2,axis=i%3==0,axes=i%5==0,outside=i%7==0;
            uint16_t flags=0x1e;
            flags|=(points?1:0)|(chain?0x20:0)|(b.inherit>=0 && b.turns?0x100:0)|(b.inherit>=0 && b.moves?0x200:0)|
                (axis?0x400:0)|(axes?0x800:0)|(b.late?0x1000:0)|(outside?0x2000:0);
            text(b.name);text("");
            put(b.rest);index(b.parent);put(int32_t(b.layer));put(flags);
            if (points) index(-1);
            else zeros(12);
            if (b.inherit>=0) {index(b.inherit);put(b.ratio);}
            if (axis) zeros(12);
            if (axes) zeros(24);
            if (outside) zeros(4);
            if (!chain) continue;
            index(chain->effector);put(int32_t(chain->loops));put(chain->step);put(int32_t(chain->links.size()));
            for (const auto &l:chain->links) {
                index(l.bone);
                put(uint8_t(l.hinge || l.box));
                if (l.hinge || l.box) {put(l.low);put(l.high);}
            }
        }
    }
};
std::vector<std::byte> model(const Skeleton &s,bool utf8,uint8_t size,int uv) {
    Writer w{{},utf8,size};
    w.head(uv);
    w.skeleton(s);
    w.zeros(8); // the sections after the bones are not read
    return w.bytes;
}
std::string refusal(std::span<const std::byte> bytes) {
    try {body_of(parse_pmx(bytes));} catch (const std::runtime_error &e) {return e.what();}
    return {};
}
}

int main() {
    // The usual skeleton as a model of its own, with hair on its head, an IK
    // chain in the hair, and the bones in no helpful order.
    const auto usual=standard_skeleton();
    auto dressed=usual;
    const int head=usual.find("頭"),first=int(usual.bones.size());
    for (int i=0;i<4;++i) dressed.bones.push_back({"髪"+std::to_string(i),i?first+i-1:head,{0,19.f-float(i),1}});
    dressed.bones.push_back({"髪ＩＫ",head,{0,16,1}});
    dressed.chains.push_back({first+4,first+3,{{first+2},{first+1}}});
    for (const auto [utf8,size,uv]:{std::tuple{false,uint8_t(2),0},{true,uint8_t(1),4},{false,uint8_t(4),2}}) {
        const auto bytes=model(dressed,utf8,size,uv);
        const auto all=parse_pmx(bytes);
        CHECK(all.bones.size()==dressed.bones.size() && all.chains.size()==dressed.chains.size());
        for (size_t i=0;i<all.bones.size();++i) {
            const auto &a=all.bones[i],&b=dressed.bones[i];
            CHECK(a.name==b.name && a.parent==b.parent && a.inherit==b.inherit && a.layer==b.layer && near(a.rest,b.rest));
        }
        const auto body=body_of(all);
        CHECK(body.find("髪1")<0 && body.find("髪ＩＫ")<0 && body.chains.size()==4 && body.find("左足ＩＫ")>=0 && body.find("右目")<0);
        CHECK(near(body.leg(),usual.leg()));
    }
    const auto bytes=model(dressed,false,2,1);
    const auto body=body_of(parse_pmx(bytes));

    // It dances as the usual one does. Files may spell the switches of a
    // chain in half width.
    Vmd step;
    key(step,"センター",{.5f,-2,0},euler(0,20,0));
    key(step,"左足ＩＫ",{1,3,-3},euler(10,0,0));
    key(step,"右ひざ",{},euler(-40,0,0));
    key(step,"左肩P",{},euler(0,0,25));
    key(step,"腰",{},euler(0,30,5));
    step.ik["右足ＩＫ"].keys={{0,false}};
    auto half=step;
    half.ik.clear();
    half.ik["右足IK"].keys={{0,false}};
    Pose a,b;
    Solver(usual,step).evaluate(0,a);
    Solver(body,half).evaluate(0,b);
    for (size_t i=0;i<body.bones.size();++i) {
        const auto n=size_t(usual.find(body.bones[i].name));
        CHECK(near(a.position[n],b.position[i]) && near(a.rotation[n],b.rotation[i]));
    }

    // Physics, layer, index, but no child before its parent.
    Skeleton order;
    order.bones={{"a",-1,{},-1,0,1},{"b"},{"c",3},{"d"},{"e",-1,{},-1,0,0,true},{"f",0}};
    order.settle();
    CHECK((order.order()==std::vector<int>{1,3,2,0,5,4}));
    Skeleton deep;
    for (int i=0;i<2000;++i) deep.bones.push_back({"x",i-1});
    try {deep.settle();CHECK(false);} catch (const std::runtime_error &) {}

    // A chain is solved where its goal stands in that order: a copy before
    // it takes the keys, a copy after it the solution.
    Skeleton leg;
    leg.bones={{"hip",-1,{0,10,0}},{"knee",0,{0,5,-.1f}},{"foot",1,{0,0,0}},{"before",-1,{},0,1},{"goal",-1,{0,0,0}},{"after",-1,{},0,1},
        {"half",-1,{},4,.5f,0,false,false,true}};
    leg.chains={{4,2,{{1,true},{0}}}};
    leg.settle();
    Vmd lift;
    key(lift,"goal",{0,3,-2});
    Solver(leg,lift).evaluate(0,a);
    CHECK(near(a.position[2],{0,3,-2},1e-3f) && near(a.own[3],Quat{0,0,0,1}) && near(a.own[5],a.own[0]) && !near(a.own[5],Quat{0,0,0,1}));
    CHECK(near(a.position[6],{0,1.5f,-1}) && near(a.own[6],Quat{0,0,0,1}));
    // The goal may also come before the bones it bends.
    Skeleton early;
    early.bones={{"goal"},{"hip",-1,{0,10,0}},{"knee",1,{0,5,-.1f}},{"foot",2,{0,0,0}}};
    early.chains={{0,3,{{2,true},{1}}}};
    early.settle();
    Pose fresh;
    Solver(early,lift).evaluate(0,fresh);
    CHECK(near(fresh.position[3],{0,3,-2},1e-3f));
    // Ranges: a knee that bends the other way, and a joint that hardly turns.
    early.chains[0].links[0].low={0,0,0};
    early.chains[0].links[0].high={2.5f,0,0};
    Solver(early,lift).evaluate(0,a);
    CHECK(near(a.position[3],{0,3,-2},1e-2f) && a.own[2].x*a.own[2].w>0);
    early.chains[0].links={{2,false,true,{-.1f,-.1f,-.1f},{.1f,.1f,.1f}}};
    Solver(early,lift).evaluate(0,a);
    CHECK(2*std::acos(std::min(std::abs(a.own[2].w),1.f))<.18f);

    // What does not serve is refused with a reason.
    auto lame=dressed;
    lame.bones[size_t(lame.find("右ひざ"))].name="knee";
    CHECK(refusal(model(lame,false,2,0))=="model without 右ひざ");
    auto turned=dressed;
    for (auto &bone:turned.bones) bone.rest.x=-bone.rest.x;
    CHECK(!refusal(model(turned,false,2,0)).empty());
    auto flat=dressed;
    for (auto &bone:flat.bones) bone.rest.y=bone.rest.z=0,bone.rest.x*=1e-3f;
    CHECK(!refusal(model(flat,false,2,0)).empty());
    auto stray=dressed;
    stray.bones[3].parent=4000;
    CHECK(!refusal(model(stray,false,2,0)).empty());
    auto ring=dressed;
    ring.bones[0].parent=5;
    CHECK(!refusal(model(ring,false,2,0)).empty());
    CHECK(refusal({})=="truncated model file" && refusal(std::as_bytes(std::span("Pmd 0123456789")))=="not a PMX model");

    // Cut anywhere, and with damaged bytes, it fails or gives a skeleton
    // that can be used.
    for (size_t n=0;n+8<bytes.size();++n) CHECK(!refusal(std::span(bytes).first(n)).empty());
    std::mt19937 random(11);
    size_t survived{};
    for (int i=0;i<6000;++i) {
        auto broken=bytes;
        for (int k=0;k<1+i%4;++k) broken[random()%broken.size()]=std::byte(random()%256);
        try {
            const auto s=body_of(parse_pmx(broken));
            Solver(s,step).evaluate(0,a);
            for (size_t n=0;n<s.bones.size();++n)
                CHECK(std::isfinite(dot(a.rotation[n],a.rotation[n])) && std::isfinite(dot(a.position[n],a.position[n])));
            ++survived;
        } catch (const std::runtime_error &) {}
    }
    CHECK(survived>100 && survived<6000);

    // A set with a model uses it. A broken model leaves the usual skeleton
    // and says why.
    namespace fs=std::filesystem;
    const auto folder=fs::absolute("pmx-case");
    fs::remove_all(folder); // created by this test only
    fs::create_directories(folder);
    std::string vmd("Vocaloid Motion Data 0002");
    vmd.resize(50);
    vmd+=std::string("\1\0\0\0",4)+std::string("\x8e\xf1",2); // one key of the neck
    vmd.resize(54+111);
    std::ofstream(folder/"dance.vmd",std::ios::binary)<<vmd;
    const auto store=[&](std::span<const std::byte> data) {
        std::ofstream(folder/"body.pmx",std::ios::binary).write(reinterpret_cast<const char *>(data.data()),std::streamsize(data.size()));
    };
    store(bytes);
    Set set;
    std::string problem;
    CHECK(read_set(folder,set,problem) && set.model.filename()=="body.pmx");
    auto show=load_performance(set);
    CHECK(show->skeleton.bones.size()==body.bones.size() && show->note.starts_with("skeleton of body.pmx"));
    store(std::span(bytes).first(bytes.size()/2));
    show=load_performance(set);
    CHECK(show->skeleton.bones.size()==usual.bones.size() && show->note=="body.pmx left out: truncated model file");
    std::cout<<"motion model checks passed\n";
}
