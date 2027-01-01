// From tests/motion_vmd.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/vmd.h"
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace mira::motion;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(double a,double b,double e=1e-4) {return std::abs(a-b)<e;}
struct File {
    std::vector<std::byte> bytes;
    void raw(const void *p,size_t n) {
        const auto b=static_cast<const std::byte *>(p);
        bytes.insert(bytes.end(),b,b+n);
    }
    template<class T> void put(T v) {raw(&v,sizeof v);}
    void text(const char *s,size_t width,char fill=0) {
        std::vector<char> field(width,fill);
        const auto n=std::min(strlen(s),width);
        memcpy(field.data(),s,n);
        if (n<width) field[n]=0;
        raw(field.data(),width);
    }
    void header(const char *model="Test") {text("Vocaloid Motion Data 0002",30);text(model,20);}
    void bone(const char *name,uint32_t frame,Vec3 p,Quat q,const uint8_t (&curves)[4][4]) {
        text(name,15,'\x7f');
        put(frame);put(p);put(q);
        // curves[channel]={x1,y1,x2,y2}. Rows repeat shifted by one byte.
        uint8_t row[16];
        for (int i=0;i<4;++i) for (int c=0;c<4;++c) row[i*4+c]=curves[c][i];
        uint8_t all[64]{};
        for (int r=0;r<4;++r) for (int i=0;i+r<16;++i) all[r*16+i]=row[i+r];
        all[2]=0x63;all[3]=0x0f; // the physics switch written by the editor
        raw(all,64);
    }
    void morph(const char *name,uint32_t frame,float w) {text(name,15);put(frame);put(w);}
    void camera(uint32_t frame,float distance,Vec3 target,uint32_t fov) {
        put(frame);put(distance);put(target);put(Vec3{0,.5f,0});
        const uint8_t c[4]={20,107,20,107};
        for (int i=0;i<6;++i) raw(c,4);
        put(fov);put(uint8_t(0));
    }
};
constexpr uint8_t line[4][4]={{20,20,107,107},{20,20,107,107},{20,20,107,107},{20,20,107,107}};
bool rejects(const File &f) {
    try {parse_vmd(f.bytes);} catch (const std::runtime_error &) {return true;}
    return false;
}
}

int main() {
    // The bezier passes its end points, is monotonic and matches a direct
    // evaluation of the parametric form.
    const Curve ease{64,0,64,127};
    CHECK(ease.at(0)==0 && ease.at(1)==1 && near(ease.at(.5f),.5,.01) && // 64 of 127 is not quite half
          ease.at(.25f)<.25f && ease.at(.75f)>.75f);
    for (float t=.1f;t<1;t+=.1f) {
        const Curve c{10,90,120,30};
        const double u=1-t,x=3*u*u*t*10/127.+3*u*t*t*120/127.+t*t*t,y=3*u*u*t*90/127.+3*u*t*t*30/127.+t*t*t;
        CHECK(near(c.at(float(x)),y,1e-3));
    }
    float last=0;
    for (int i=0;i<=100;++i) {const float v=ease.at(i/100.f);CHECK(v>=last);last=v;}

    // Shift-JIS names, unsorted and repeated records, separate curves.
    File f;
    f.header("\x8f\x89\x89\xb9"); // 初音
    f.put(uint32_t(4));
    const char *center="\x83\x5a\x83\x93\x83\x5e\x81\x5b"; // センター
    const uint8_t mixed[4][4]={{20,20,107,107},{64,0,64,127},{0,127,0,127},{127,0,127,0}};
    const float h=std::sqrt(.5f);
    f.bone(center,30,{3,3,3},{0,h,0,h},mixed);
    f.bone(center,0,{9,9,9},{0,0,0,1},line);
    f.bone(center,0,{0,0,0},{0,0,0,2},line);
    f.bone(center,60,{std::numeric_limits<float>::quiet_NaN(),0,0},{0,0,0,1},line);
    f.put(uint32_t(2));
    f.morph("\x82\xa0",10,0);f.morph("\x82\xa0",20,1); // あ
    f.put(uint32_t(3));
    f.camera(0,-45,{0,10,0},30);f.camera(10,-35,{0,10,0},40);f.camera(11,-5,{1,1,1},50);
    f.put(uint32_t(0));f.put(uint32_t(0));
    f.put(uint32_t(1));
    f.put(uint32_t(15));f.put(uint8_t(1));f.put(uint32_t(1));
    const char *leg="\x8d\xb6\x91\xab\x82\x68\x82\x6a"; // 左足ＩＫ
    f.text(leg,20);f.put(uint8_t(0));
    const auto v=parse_vmd(f.bytes);
    CHECK(v.model=="\xe5\x88\x9d\xe9\x9f\xb3" && v.last==30 && v.discarded==1 && !v.cut);
    const auto &track=v.bones.at("\xe3\x82\xbb\xe3\x83\xb3\xe3\x82\xbf\xe3\x83\xbc");
    CHECK(track.keys.size()==2 && track.keys[0].position.x==0 && track.keys[0].rotation.w==1);
    const auto half=sample(track,15);
    CHECK(near(half.position.x,1.5) && near(half.position.y,1.5,.03));
    CHECK(sample(track,7.5).position.z>2 && near(sample(track,7.5).position.x,.75));
    CHECK(sample(track,15).rotation.y<.2f); // the late rotation curve
    CHECK(sample(track,-5).position.x==0 && sample(track,1e9).position.x==3);
    const auto &mouth=v.morphs.at("\xe3\x81\x82");
    CHECK(sample(mouth,5)==0 && near(sample(mouth,15),.5) && sample(mouth,99)==1);
    // Neighbouring camera keys far apart cut. Others interpolate.
    CHECK(near(sample(v.camera,5).distance,-40) && near(sample(v.camera,5).fov,35));
    CHECK(sample(v.camera,10.9).distance==-35 && sample(v.camera,11).distance==-5);
    // A camera baked frame by frame has keys on every frame and no cuts.
    File baked;
    baked.header();baked.put(uint32_t(0));baked.put(uint32_t(0));baked.put(uint32_t(60));
    for (uint32_t i=0;i<60;++i) baked.camera(i,-45+float(i)*.2f+(i>=40?20:0),{0,10,0},30);
    const auto smooth=parse_vmd(baked.bytes).camera;
    CHECK(near(sample(smooth,10.5).distance,-42.9,1e-3) && smooth.keys[40].cut && !smooth.keys[39].cut && !smooth.keys[41].cut);
    CHECK(near(sample(smooth,39.9).distance,-37.2,1e-3));
    // Without the repeated rows the first one holds all four curves.
    File plain;
    plain.header();plain.put(uint32_t(2));
    plain.bone("a",0,{0,0,0},{0,0,0,1},line);
    plain.bone("a",10,{0,0,10},{0,0,0,1},mixed);
    const auto first=plain.bytes.size()-64;
    std::fill(plain.bytes.begin()+ptrdiff_t(first+16),plain.bytes.end(),std::byte{});
    plain.bytes[first+2]=std::byte{0};plain.bytes[first+3]=std::byte{127};
    plain.put(uint32_t(0));
    const auto sparse=parse_vmd(plain.bytes).bones.at("a").keys[1];
    CHECK(sparse.curves[2].x1==0 && sparse.curves[2].y1==127 && sparse.curves[3].x1==127 && sparse.curves[3].y1==0);
    const auto &ik=v.ik.at("\xe5\xb7\xa6\xe8\xb6\xb3\xef\xbc\xa9\xef\xbc\xab");
    CHECK(sample(ik,14) && !sample(ik,15) && !sample(ik,100));

    // Optional sections may be missing or cut short. Motion records may not.
    File bare;
    bare.header();bare.put(uint32_t(0));bare.put(uint32_t(0));
    CHECK(!parse_vmd(bare.bytes).cut);
    bare.put(uint32_t(9));
    CHECK(parse_vmd(bare.bytes).cut);
    File old;
    old.text("Vocaloid Motion Data file",30);old.text("Old",10);old.put(uint32_t(0));old.put(uint32_t(0));
    CHECK(parse_vmd(old.bytes).model=="Old");
    File bad;
    bad.text("Something else",50);
    CHECK(rejects(bad) && rejects(File{}));
    File huge;
    huge.header();huge.put(uint32_t(0xffffffff));
    CHECK(rejects(huge));
    std::cout<<"motion file checks passed\n";
}
