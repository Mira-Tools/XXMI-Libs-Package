#include "rig.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace mira::rig {
namespace role {
namespace {
constexpr const char *parts[perSide]={"clavicle","upperarm","forearm","hand",
    "finger0","finger01","finger02","finger1","finger11","finger12","finger2","finger21","finger22",
    "finger3","finger31","finger32","finger4","finger41","finger42","thigh","calf","foot","toe0",
    "uparmtwist","uparmtwist1","uparmtwist2","foretwist","foretwist1","foretwist2"};
constexpr const char *middle[first]={"","pelvis","spine","spine1","spine2","neck","head",""};
}
std::string name(int r) {
    if (r<=none || r>=count || r==torso) return {};
    if (r<first) return std::string("bip001")+middle[r];
    return std::string("bip001")+(left(r)?"l":"r")+parts[part(r)];
}
std::string label(int r) {
    if (r==torso) return "torso";
    if (r<=none || r>=count) return "none";
    if (r<first) return middle[r];
    return std::string(left(r)?"left ":"right ")+parts[part(r)];
}
}

Shape measure(const Mesh &mesh,Range range) {
    Shape s;
    s.range=range;
    std::vector<char> taken(mesh.positions.size());
    struct Sum {double mass{},x{},y{},z{},xx{},xy{},xz{},yy{},yz{},zz{};Vec3 low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};};
    std::vector<Sum> sums;
    std::unordered_map<uint32_t,Sum> seams;
    const auto add=[](Sum &t,Vec3 p,double w) {
        t.mass+=w;t.x+=w*p.x;t.y+=w*p.y;t.z+=w*p.z;
        t.xx+=w*p.x*p.x;t.xy+=w*p.x*p.y;t.xz+=w*p.x*p.z;t.yy+=w*p.y*p.y;t.yz+=w*p.y*p.z;t.zz+=w*p.z*p.z;
    };
    const size_t end=std::min<size_t>(mesh.indices.size(),size_t(range.first)+range.count);
    for (size_t i=range.first;i<end;++i) {
        const int64_t v=int64_t(mesh.indices[i])+range.base;
        if (v<0 || size_t(v)>=taken.size() || taken[size_t(v)]) continue;
        taken[size_t(v)]=1;
        ++s.vertices;
        const auto p=mesh.positions[size_t(v)];
        if (!std::isfinite(p.x+p.y+p.z)) continue;
        const auto &bones=mesh.bones[size_t(v)];
        const auto &weights=mesh.weights[size_t(v)];
        for (size_t k=0;k<8;++k) if (weights[k]) {
            if (bones[k]>=sums.size()) sums.resize(size_t(bones[k])+1);
            const double w=weights[k]/255.;
            auto &t=sums[bones[k]];
            add(t,p,w);
            // A vertex that barely touches a bone says nothing about its extent.
            if (weights[k]>=64) {
                t.low={std::min(t.low.x,p.x),std::min(t.low.y,p.y),std::min(t.low.z,p.z)};
                t.high={std::max(t.high.x,p.x),std::max(t.high.y,p.y),std::max(t.high.z,p.z)};
            }
            for (size_t j=k+1;j<8;++j) if (weights[j] && bones[j]!=bones[k]) {
                const uint32_t a=std::min(bones[k],bones[j]),b=std::max(bones[k],bones[j]);
                add(seams[a<<16|b],p,w*weights[j]/255.);
            }
        }
    }
    std::vector<int> index(sums.size(),-1);
    for (size_t i=0;i<sums.size();++i) if (const auto &t=sums[i];t.mass>0) {
        Shape::Slot slot;
        slot.slot=uint16_t(i);
        slot.mass=t.mass;
        const double x=t.x/t.mass,y=t.y/t.mass,z=t.z/t.mass;
        slot.mean={float(x),float(y),float(z)};
        slot.spread={t.xx/t.mass-x*x,t.xy/t.mass-x*y,t.xz/t.mass-x*z,t.yy/t.mass-y*y,t.yz/t.mass-y*z,t.zz/t.mass-z*z};
        slot.low=t.low.x<=t.high.x?t.low:slot.mean;
        slot.high=t.low.x<=t.high.x?t.high:slot.mean;
        index[i]=int(s.slots.size());
        s.slots.push_back(slot);
    }
    for (const auto &[key,t]:seams) if (t.mass>1e-6)
        s.seams.push_back({uint16_t(index[key>>16]),uint16_t(index[key&0xffff]),t.mass,
                           {float(t.x/t.mass),float(t.y/t.mass),float(t.z/t.mass)}});
    std::sort(s.seams.begin(),s.seams.end(),[](const auto &a,const auto &b) {return a.a!=b.a?a.a<b.a:a.b<b.b;});
    return s;
}

uint64_t fingerprint(const Mesh &mesh) {
    uint64_t h=0xcbf29ce484222325;
    const auto mix=[&](const void *data,size_t size) {
        const auto p=static_cast<const uint8_t *>(data);
        size_t i=0;
        for (;i+8<=size;i+=8) {
            uint64_t v;
            std::memcpy(&v,p+i,8);
            h=std::rotl((h^v)*0x9e3779b97f4a7c15,29);
        }
        for (;i<size;++i) h=(h^p[i])*0x100000001b3;
    };
    mix(mesh.positions.data(),mesh.positions.size()*sizeof(Vec3));
    mix(mesh.bones.data(),mesh.bones.size()*sizeof(mesh.bones[0]));
    mix(mesh.weights.data(),mesh.weights.size()*sizeof(mesh.weights[0]));
    const uint64_t counts[]{mesh.positions.size(),mesh.indices.size()};
    mix(counts,sizeof counts);
    h^=h>>31;
    return h?h:1;
}

Observer::Observer(std::vector<Shape> sections):shapes(std::move(sections)) {
    for (const auto &s:shapes) {
        firstSlot.push_back(uint32_t(slots));
        slots+=s.slots.size();
    }
    group.assign(slots,0);
    groups=slots?1:0;
}

bool Observer::add(std::span<const float *const> tables) {
    if (tables.size()!=shapes.size() || !slots) return false;
    std::vector<Affine> now(slots);
    size_t shown{},broken{};
    const auto &previous=samples.empty()?now:samples.back();
    float change=samples.empty()?360.f:0.f;
    for (size_t s=0;s<shapes.size();++s) {
        const auto &list=shapes[s].slots;
        for (size_t i=0;i<list.size();++i) {
            auto &to=now[firstSlot[s]+i];
            // Every frame must show the whole body: bones are told apart by comparing them within one frame.
            if (!tables[s]) return false;
            to=load(tables[s]+size_t(list[i].slot)*12);
            ++shown;
            bool finite=true;
            for (const float v:to.m) finite=finite && std::isfinite(v) && std::abs(v)<1e5f;
            if (!finite) return false;
            const float d=determinant(to);
            broken+=!(d>.01f && d<100);
            if (!samples.empty()) {
                // The trace of the relative turn, cheap and good enough to tell a still frame.
                const auto &was=previous[firstSlot[s]+i];
                float squares{};
                for (const int k:{0,1,2,4,5,6,8,9,10}) squares+=(to.m[k]-was.m[k])*(to.m[k]-was.m[k]);
                change=std::max(change,std::sqrt(squares*.5f)*180/math::pi);
            }
        }
    }
    // Something else than a table of bones, or a body mostly hidden.
    if (!shown || broken*2>shown) return false;
    if (samples.size()>1) moved=std::max(moved,std::min(change,180.f));
    if (change<.05f) return false;
    // Slots that always hold the same bits show the same bone.
    struct Key {uint32_t group;std::array<uint32_t,12> bits;bool operator==(const Key &) const=default;};
    struct Hash {size_t operator()(const Key &k) const {
        uint64_t h=k.group*0x9e3779b97f4a7c15;
        for (const auto b:k.bits) h=std::rotl((h^b)*0x9e3779b97f4a7c15,29);
        return size_t(h);
    }};
    std::unordered_map<Key,uint32_t,Hash> parts;
    parts.reserve(slots);
    for (size_t i=0;i<slots;++i) {
        Key k{group[i],{}};
        std::memcpy(k.bits.data(),now[i].m,48);
        group[i]=parts.try_emplace(k,uint32_t(parts.size())).first->second;
    }
    groups=uint32_t(parts.size());
    ++seen;
    if (samples.size()<capacity) samples.push_back(std::move(now));
    else {
        // An even sample of everything shown, without keeping it all. The last one stays the last.
        const uint64_t at=(seen*0x9e3779b97f4a7c15>>17)%seen;
        if (at<capacity-1) samples[size_t(at)]=std::move(samples.back());
        samples.back()=std::move(now);
    }
    return true;
}
}
