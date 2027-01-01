// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "pmx.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace mira::motion {
namespace {
// Counts come from the file and are only trusted as far as it reaches.
constexpr int32_t maxBones=16384,maxLinks=255,maxLoops=256;
// Far beyond any model, and small enough that a pose stays finite.
constexpr float maxValue=1e5f,maxRatio=16;
enum Flag : uint16_t {PointsToBone=1,Ik=0x20,InheritsTurn=0x100,InheritsMove=0x200,FixedAxis=0x400,LocalAxes=0x800,
    AfterPhysics=0x1000,OutsideParent=0x2000};

class Reader {
    std::span<const std::byte> rest;
public:
    bool utf8{};
    explicit Reader(std::span<const std::byte> bytes):rest(bytes) {}
    const std::byte *take(uint64_t size) {
        if (size>rest.size()) throw std::runtime_error("truncated model file");
        const auto at=rest.data();
        rest=rest.subspan(size_t(size));
        return at;
    }
    template<class T> T value() {
        T v;
        std::memcpy(&v,take(sizeof v),sizeof v);
        return v;
    }
    int32_t count(size_t smallest) {
        const auto n=value<int32_t>();
        if (n<0 || uint64_t(n)*smallest>rest.size()) throw std::runtime_error("truncated model file");
        return n;
    }
    // Of a bone, -1 for none.
    int index(uint8_t size) {
        return size==1?value<int8_t>():size==2?value<int16_t>():value<int32_t>();
    }
    Vec3 vector() {
        const auto v=value<Vec3>();
        for (const float f:{v.x,v.y,v.z}) if (!(std::abs(f)<maxValue)) throw std::runtime_error("model value out of range");
        return v;
    }
    void skip_text() {take(uint64_t(count(1)));}
    std::string text() {
        const auto size=count(1);
        const auto at=take(uint64_t(size));
        if (utf8) return {reinterpret_cast<const char *>(at),size_t(size)};
        std::wstring wide(size_t(size)/2,L'\0');
        std::memcpy(wide.data(),at,wide.size()*2);
        std::string out(wide.size()*3,'\0');
        const int bytes=wide.empty()?0:WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),out.data(),int(out.size()),nullptr,nullptr);
        out.resize(size_t(std::max(bytes,0)));
        return out;
    }
};

// What a body needs and what it can do without. Sided names stand without
// the side.
constexpr const char *needed[]={"下半身","上半身","首","頭"},*neededSided[]={"肩","腕","ひじ","手首","足","ひざ","足首"};
constexpr const char *useful[]={"センター","グルーブ","腰","上半身1","上半身2","上半身3"},
    *usefulSided[]={"肩P","肩C","腕捩","手捩","つま先","足D","ひざD","足首D","足先EX","親指０","親指１","親指２","人指１","人指２","人指３",
        "中指１","中指２","中指３","薬指１","薬指２","薬指３","小指１","小指２","小指３"};
}

Skeleton parse_pmx(std::span<const std::byte> bytes) {
    Reader in(bytes);
    if (std::memcmp(in.take(4),"PMX ",4)) throw std::runtime_error("not a PMX model");
    const auto version=in.value<float>();
    if (version!=2.0f && version!=2.1f) throw std::runtime_error("unknown PMX version");
    const auto globals=in.value<uint8_t>();
    if (globals<8) throw std::runtime_error("malformed model header");
    uint8_t info[8];
    std::memcpy(info,in.take(globals),sizeof info);
    const auto [encoding,layers,vertexSize,textureSize,materialSize,boneSize,morphSize,bodySize]=info;
    for (const auto size:{vertexSize,textureSize,materialSize,boneSize,morphSize,bodySize})
        if (size!=1 && size!=2 && size!=4) throw std::runtime_error("malformed model header");
    if (encoding>1 || layers>4) throw std::runtime_error("malformed model header");
    in.utf8=encoding==1;
    for (int i=0;i<4;++i) in.skip_text(); // names and comments
    const uint64_t vertexBytes=32+16u*layers;
    for (auto n=in.count(size_t(vertexBytes)+boneSize+5);n;--n) {
        in.take(vertexBytes);
        uint64_t weights{};
        switch (in.value<uint8_t>()) {
            case 0:weights=boneSize;break;
            case 1:weights=2u*boneSize+4;break;
            case 2:case 4:weights=4u*boneSize+16;break;
            case 3:weights=2u*boneSize+40;break;
            default:throw std::runtime_error("unknown vertex weights");
        }
        in.take(weights+4);
    }
    in.take(uint64_t(in.count(vertexSize))*vertexSize); // faces
    for (auto n=in.count(4);n;--n) in.skip_text();      // textures
    for (auto n=in.count(80);n;--n) {                   // materials
        in.skip_text();in.skip_text();
        in.take(65+2u*textureSize+1);
        in.take(in.value<uint8_t>()?1:textureSize);
        in.skip_text();
        in.take(4);
    }

    Skeleton out;
    const auto bones=in.count(27u+boneSize);
    if (bones>maxBones) throw std::runtime_error("too many bones");
    for (int i=0;i<bones;++i) {
        Bone b;
        b.name=in.text();
        in.skip_text();
        b.rest=in.vector();
        b.parent=in.index(boneSize);
        b.layer=in.value<int32_t>();
        const auto flags=in.value<uint16_t>();
        b.late=flags&AfterPhysics;
        in.take(flags&PointsToBone?boneSize:sizeof(Vec3));
        if (flags&(InheritsTurn|InheritsMove)) {
            b.inherit=in.index(boneSize);
            b.ratio=in.value<float>();
            b.turns=flags&InheritsTurn;
            b.moves=flags&InheritsMove;
            if (!(std::abs(b.ratio)<=maxRatio)) throw std::runtime_error("model value out of range");
        }
        if (flags&FixedAxis) in.take(sizeof(Vec3));
        if (flags&LocalAxes) in.take(2*sizeof(Vec3));
        if (flags&OutsideParent) in.take(4);
        if (flags&Ik) {
            Chain c{i,in.index(boneSize)};
            c.loops=std::clamp(in.value<int32_t>(),1,maxLoops);
            c.step=in.value<float>();
            if (!(c.step>0) || !std::isfinite(c.step)) c.step=math::pi;
            const auto links=in.count(boneSize+1u);
            if (links>maxLinks) throw std::runtime_error("IK chain too long");
            for (int k=0;k<links;++k) {
                Link l{in.index(boneSize)};
                if (in.value<uint8_t>()) {
                    const auto a=in.vector(),z=in.vector();
                    l.low={std::min(a.x,z.x),std::min(a.y,z.y),std::min(a.z,z.z)};
                    l.high={std::max(a.x,z.x),std::max(a.y,z.y),std::max(a.z,z.z)};
                    const auto none=[](float low,float high) {return std::abs(low)<1e-4f && std::abs(high)<1e-4f;};
                    l.hinge=none(l.low.y,l.high.y) && none(l.low.z,l.high.z);
                    l.box=!l.hinge;
                }
                if (l.bone>=0) c.links.push_back(l);
            }
            if (c.effector>=0 && !c.links.empty()) out.chains.push_back(std::move(c));
        }
        out.bones.push_back(std::move(b));
    }
    return out;
}

Skeleton body_of(const Skeleton &model) {
    // Checks every reference before one is followed.
    auto whole=model;
    whole.settle();
    std::vector<char> kept(model.bones.size());
    std::vector<int> open;
    const auto keep=[&](int bone) {if (bone>=0 && !kept[size_t(bone)]) {kept[size_t(bone)]=1;open.push_back(bone);}};
    std::string missing;
    const auto want=[&](const std::string &name,bool must) {
        const int bone=model.find(name);
        if (bone<0 && must) missing+=(missing.empty()?"":",")+name;
        keep(bone);
    };
    for (const auto name:needed) want(name,true);
    for (const auto name:useful) want(name,false);
    for (const std::string side:{"左","右"}) {
        for (const auto name:neededSided) want(side+name,true);
        for (const auto name:usefulSided) want(side+name,false);
    }
    if (!missing.empty()) throw std::runtime_error("model without "+missing);
    std::vector<char> used(model.chains.size());
    while (!open.empty()) {
        for (;!open.empty();) {
            const auto &b=model.bones[size_t(open.back())];
            open.pop_back();
            keep(b.parent);
            keep(b.inherit);
        }
        for (size_t i=0;i<model.chains.size();++i) {
            const auto &c=model.chains[i];
            if (used[i] || std::none_of(c.links.begin(),c.links.end(),[&](const Link &l) {return kept[size_t(l.bone)]!=0;})) continue;
            used[i]=1;
            keep(c.goal);
            keep(c.effector);
            for (const auto &l:c.links) keep(l.bone);
        }
    }
    Skeleton out;
    std::vector<int> place(model.bones.size(),-1);
    for (size_t i=0;i<model.bones.size();++i) if (kept[i]) {
        place[i]=int(out.bones.size());
        out.bones.push_back(model.bones[i]);
    }
    const auto move=[&](int &bone) {if (bone>=0) bone=place[size_t(bone)];};
    for (auto &b:out.bones) {move(b.parent);move(b.inherit);}
    for (size_t i=0;i<model.chains.size();++i) if (used[i]) {
        auto c=model.chains[i];
        move(c.goal);move(c.effector);
        for (auto &l:c.links) move(l.bone);
        out.chains.push_back(std::move(c));
    }
    out.settle();
    const auto at=[&](const char *name) {return out.bones[size_t(out.find(name))].rest;};
    // Units of about 8 cm. A model has legs of about 10 and faces -Z.
    if (!(out.leg()>.1f && out.leg()<1000)) throw std::runtime_error("model without legs of a usable length");
    if (!(at("左足").x>at("右足").x)) throw std::runtime_error("model faces an unexpected way");
    return out;
}

Skeleton read_pmx(const std::filesystem::path &path) {
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    if (error) throw std::runtime_error("model file not found");
    if (size>maxPmxBytes) throw std::runtime_error("model file too large");
    std::vector<std::byte> bytes{size_t(size)};
    std::FILE *opened{};
    _wfopen_s(&opened,path.c_str(),L"rb");
    const std::unique_ptr<std::FILE,decltype([](std::FILE *f) {std::fclose(f);})> file(opened);
    if (!file || std::fread(bytes.data(),1,bytes.size(),file.get())!=bytes.size())
        throw std::runtime_error("model file could not be read");
    return body_of(parse_pmx(bytes));
}
}
