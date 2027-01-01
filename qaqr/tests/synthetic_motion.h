#pragma once
// A dance made of random keys, as wild as real ones: arms over the head, high kicks, turns and squats.
#include "../../DirectX11/Mira/motion/skeleton.h"
#include <random>

namespace synthetic {
inline mira::motion::Vmd dance_motion(unsigned seed,uint32_t length=240,uint32_t step=12) {
    using namespace mira::motion;
    using mira::math::euler;
    Vmd v;
    std::mt19937 random(seed*13+1);
    const auto real=[&](float a,float b) {return std::uniform_real_distribution<float>(a,b)(random);};
    const auto turns=[&](const std::string &bone,float x,float y,float z,float px=0,float py=0,float pz=0) {
        for (uint32_t f=0;f<=length;f+=step) v.bones[bone].keys.push_back({f,{px*real(-1,1),py*real(-1,1),pz*real(-1,1)},euler(x*real(-1,1),y*real(-1,1),z*real(-1,1)),{}});
    };
    for (uint32_t f=0;f<=length;f+=step) v.bones["センター"].keys.push_back({f,{real(-3,3),real(-4,0),real(-3,3)},{0,0,0,1},{}});
    turns("全ての親",0,60,0);
    turns("上半身",20,25,15);turns("上半身2",15,20,10);turns("下半身",12,25,10);turns("首",15,30,10);turns("頭",20,35,15);
    for (const std::string side:{"左","右"}) {
        const float s=side=="左"?1.f:-1.f;
        turns(side+"肩",8,8,12);
        for (uint32_t f=0;f<=length;f+=step) {
            v.bones[side+"腕"].keys.push_back({f,{0,0,0},euler(real(-50,30),s*real(-30,60),s*real(-35,110)),{}});
            v.bones[side+"ひじ"].keys.push_back({f,{0,0,0},euler(0,s*real(0,120),0),{}});
            const auto wrist=mira::math::axis_angle({s*.7f,-.7f,0},real(-70,70));
            v.bones[side+"手首"].keys.push_back({f,{0,0,0},euler(real(-20,20),real(-20,20),real(-30,30))*wrist,{}});
            v.bones[side+"足ＩＫ"].keys.push_back({f,{s*real(-1,3),std::max(0.f,real(-6,7)),real(-6,4)},euler(real(-30,20),real(-30,30),0),{}});
        }
        for (const char *finger:{"人指","中指","薬指","小指"}) for (const char *joint:{"１","２","３"}) turns(side+finger+joint,0,0,40);
        turns(side+"親指１",10,20,10);
    }
    v.last=length;
    return v;
}
}

#include <windows.h>
#include <fstream>
namespace synthetic {
// Writes a motion the way the editor does, names in Shift-JIS.
inline void save_vmd(const std::filesystem::path &path,const mira::motion::Vmd &v) {
    std::string out;
    const auto put=[&](const auto &x) {out.append(reinterpret_cast<const char *>(&x),sizeof x);};
    const auto name=[&](const std::string &utf8,size_t width) {
        wchar_t wide[64];
        const int n=MultiByteToWideChar(CP_UTF8,0,utf8.data(),int(utf8.size()),wide,64);
        char jis[64]{};
        WideCharToMultiByte(932,0,wide,n,jis,64,nullptr,nullptr);
        out.append(jis,width);
    };
    char header[50]="Vocaloid Motion Data 0002";
    out.append(header,50);
    uint32_t keys{};
    for (const auto &[_,t]:v.bones) keys+=uint32_t(t.keys.size());
    put(keys);
    for (const auto &[bone,t]:v.bones) for (const auto &k:t.keys) {
        name(bone,15);
        put(k.frame);put(k.position);put(k.rotation);
        uint8_t curve[64]{};
        for (int i=0;i<16;++i) curve[i]=i<8?20:107;
        for (int r=1;r<4;++r) for (int i=0;i+r<16;++i) curve[r*16+i]=curve[i+r];
        out.append(reinterpret_cast<const char *>(curve),64);
    }
    keys=0;
    for (const auto &[_,t]:v.morphs) keys+=uint32_t(t.keys.size());
    put(keys);
    for (const auto &[morph,t]:v.morphs) for (const auto &k:t.keys) {name(morph,15);put(k.frame);put(k.weight);}
    put(uint32_t(v.camera.keys.size()));
    for (const auto &k:v.camera.keys) {
        put(k.frame);put(k.distance);put(k.target);put(k.angles);
        const uint8_t c[4]={20,107,20,107};
        for (int i=0;i<6;++i) out.append(reinterpret_cast<const char *>(c),4);
        put(uint32_t(k.fov));put(uint8_t(0));
    }
    put(uint32_t(0));put(uint32_t(0));put(uint32_t(0));
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path,std::ios::binary)<<out;
}
}
