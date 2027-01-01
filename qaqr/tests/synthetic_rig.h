#pragma once
// The rig of a made-up character as its maker knows it, and its skin in a pose.
#include "synthetic_character.h"

namespace synthetic {
// The rig as the maker of the character knows it.
inline rig::Rig truth(const Character &c) {
    using namespace rig;
    Rig r;
    r.right[0]=c.right.x;r.right[1]=c.right.y;
    r.height=c.style.height;
    std::vector<int> role(c.joints.size());
    const auto name=[&](const char *n,int k) {if (const int b=c.find(n);b>=0) role[size_t(b)]=k;};
    name("Pelvis",role::pelvis);name("Neck",role::neck);name("Head",role::head);
    for (int i=0;i<c.style.spines;++i) name(("Spine"+std::to_string(i)).c_str(),i==0?role::spine:c.style.spines==2?role::spine1:i==c.style.spines-1?role::spine2:
        i==(c.style.spines-1)/2+(c.style.spines>3?1:0)?role::spine1:role::torso);
    for (const bool left:{true,false}) {
        const std::string p=left?"L_":"R_";
        const auto part=[&](const char *n,role::Part k,int o=0) {name((p+n).c_str(),role::of(k,left,o));};
        part("Clavicle",role::clavicle);part("UpperArm",role::upperarm);part("Forearm",role::forearm);part("Hand",role::hand);
        part("Thigh",role::thigh);part("Calf",role::calf);part("Foot",role::foot);part("Toe",role::toe);
        for (int f=0;f<5;++f) for (int j=0;j<3;++j) part(("Finger"+std::to_string(f)+std::to_string(j)).c_str(),role::Part(role::finger+3*f),j);
    }
    std::vector<int> index(c.joints.size(),-1);
    for (int pass=0;pass<2;++pass) for (size_t i=0;i<c.joints.size();++i) {
        const auto &j=c.joints[i];
        if ((role[i]!=0)!=(pass==0)) continue;
        Bone b;
        b.role=role[i];
        b.joint=j.at;
        int up=j.parent;
        // Shoulders are carried by the chest, also in skeletons that hang them from the neck.
        if (c.style.clavicleOnNeck && up>=0 && c.joints[size_t(up)].name=="Neck" && j.name!="Head") up=c.joints[size_t(up)].parent;
        while (up>=0 && role[size_t(up)]==0) up=c.joints[size_t(up)].parent;
        if (pass==0) {b.parent=up<0?-1:index[size_t(up)];b.anchor=int(r.bones.size());}
        else {
            b.anchor=up<0?0:index[size_t(up)];
            b.parent=j.parent>=0 && index[size_t(j.parent)]>=0?index[size_t(j.parent)]:b.anchor;
            const bool plate=j.name.find("Plate")==0 || j.name=="Sheath" || j.name=="ShoulderPad";
            b.kind=j.cloth?Kind::Cloth:plate?Kind::Rigid:Kind::Face;
            const std::string side=j.name.substr(0,2);
            const auto of=[&](const char *n) {return index[size_t(c.find(side+n))];};
            if (const auto at=j.name.find("ForeTwist");at!=j.name.npos) {b.kind=Kind::Twist;b.second=of("Hand");b.share=float(j.name.back()-'0'+1)/float(c.style.foreTwists+1);}
            else if (j.name.find("UpArmTwist")!=j.name.npos) {b.kind=Kind::Twist;b.second=b.anchor;b.share=-.4f;}
            else if (j.name.find("ThighTwist")!=j.name.npos) {b.kind=Kind::Twist;b.second=b.anchor;b.share=0;}
            else if (j.name.find("Helper")!=j.name.npos) {b.kind=Kind::Blend;b.second=of("Forearm");b.share=.5f;b.joint=c.joints[size_t(c.find(side+"Forearm"))].at;}
        }
        index[i]=int(r.bones.size());
        r.bones.push_back(b);
    }
    for (size_t s=0;s<c.tables.size();++s) {
        Section q;
        q.range=c.ranges[s];
        for (size_t i=0;i<c.tables[s].size();++i) {q.slots.push_back(uint16_t(i));q.bones.push_back(int16_t(index[size_t(c.tables[s][i])]));}
        r.sections.push_back(std::move(q));
    }
    return r;
}
inline std::vector<Vec3> skin(const Character &c,const std::vector<std::vector<Affine>> &tables) {
    std::vector<Vec3> out(c.vertices.size());
    for (size_t v=0;v<out.size();++v) {
        const auto &table=tables[size_t(c.vertices[v].section)];
        for (size_t k=0;k<8;++k) if (const float w=c.mesh.weights[v][k]/255.f;w>0) out[v]=out[v]+rig::transform(table[c.mesh.bones[v][k]],c.mesh.positions[v])*w;
    }
    return out;
}
}
