#include "rig.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <type_traits>

namespace mira::rig {
namespace {
constexpr char magic[8]={'M','I','R','A','R','I','G',0};
constexpr size_t maxBytes=size_t(1)<<20;
uint64_t checksum(const std::string &s) {
    uint64_t h=0xcbf29ce484222325;
    for (const char c:s) h=(h^uint8_t(c))*0x100000001b3;
    return h;
}
std::filesystem::path file(const std::filesystem::path &folder,uint64_t mesh) {
    wchar_t name[32];
    swprintf_s(name,L"%016llx.rig",static_cast<unsigned long long>(mesh));
    return folder/name;
}
struct Writer {
    std::string out;
    template<class T> void put(const T &v) {
        static_assert(std::is_trivially_copyable_v<T>);
        out.append(reinterpret_cast<const char *>(&v),sizeof v);
    }
};
struct Reader {
    const std::string &in;
    size_t at{};
    bool good=true;
    template<class T> T take() {
        T v{};
        if (!good || in.size()-at<sizeof v) {good=false;return v;}
        std::memcpy(&v,in.data()+at,sizeof v);
        at+=sizeof v;
        return v;
    }
    size_t count(size_t most) {
        const auto n=take<uint32_t>();
        if (n>most) good=false;
        return good?n:0;
    }
};
}

bool save(const std::filesystem::path &folder,const Rig &rig) noexcept {
    try {
        Writer w;
        w.put(rig.mesh);
        w.put(rig.right);w.put(rig.height);w.put(rig.confidence);
        w.put(uint32_t(rig.bones.size()));
        for (const auto &b:rig.bones) {
            w.put(int16_t(b.parent));w.put(int16_t(b.anchor));w.put(uint8_t(b.role));w.put(b.kind);w.put(int16_t(b.second));w.put(b.share);w.put(b.joint);w.put(b.error);
        }
        w.put(uint32_t(rig.sections.size()));
        for (const auto &s:rig.sections) {
            w.put(s.range);
            w.put(uint32_t(s.slots.size()));
            for (const auto v:s.slots) w.put(v);
            for (const auto v:s.bones) w.put(v);
        }
        Writer head;
        head.out.append(magic,sizeof magic);
        head.put(Rig::version);
        head.put(checksum(w.out));
        std::filesystem::create_directories(folder);
        const auto path=file(folder,rig.mesh);
        auto temporary=path;
        temporary+=L".new";
        {
            std::ofstream out(temporary,std::ios::binary|std::ios::trunc);
            out.write(head.out.data(),std::streamsize(head.out.size()));
            out.write(w.out.data(),std::streamsize(w.out.size()));
            if (!out.flush()) return false;
        }
        return MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)!=0;
    } catch (...) {return false;}
}

bool load(const std::filesystem::path &folder,uint64_t mesh,Rig &rig) noexcept {
    try {
        std::ifstream in(file(folder,mesh),std::ios::binary);
        if (!in) return false;
        std::string text{std::istreambuf_iterator<char>(in),{}};
        constexpr size_t header=sizeof magic+sizeof(uint32_t)+sizeof(uint64_t);
        if (text.size()<header || text.size()>maxBytes || std::memcmp(text.data(),magic,sizeof magic)) return false;
        uint32_t version;
        uint64_t sum;
        std::memcpy(&version,text.data()+sizeof magic,sizeof version);
        std::memcpy(&sum,text.data()+sizeof magic+sizeof version,sizeof sum);
        text.erase(0,header);
        if (version!=Rig::version || sum!=checksum(text)) return false;
        Reader r{text};
        Rig out;
        out.mesh=r.take<uint64_t>();
        out.right[0]=r.take<float>();out.right[1]=r.take<float>();
        out.height=r.take<float>();out.confidence=r.take<float>();
        const size_t bones=r.count(4096);
        for (size_t i=0;i<bones && r.good;++i) {
            Bone b;
            b.parent=r.take<int16_t>();b.anchor=r.take<int16_t>();b.role=r.take<uint8_t>();b.kind=r.take<Kind>();
            b.second=r.take<int16_t>();b.share=r.take<float>();
            b.joint=r.take<Vec3>();b.error=r.take<float>();
            if (b.parent>=int(i) || b.parent< -1 || b.anchor>int(i) || b.anchor<0 || b.role>=role::count ||
                b.second< -1 || b.second>=int(bones) || b.kind>Kind::Blend || !std::isfinite(b.share)) return false;
            out.bones.push_back(b);
        }
        const size_t sections=r.count(1024);
        for (size_t i=0;i<sections && r.good;++i) {
            Section s;
            s.range.first=r.take<uint32_t>();s.range.count=r.take<uint32_t>();s.range.base=r.take<int32_t>();
            const size_t slots=r.count(4096);
            for (size_t k=0;k<slots && r.good;++k) s.slots.push_back(r.take<uint16_t>());
            for (size_t k=0;k<slots && r.good;++k) {
                s.bones.push_back(r.take<int16_t>());
                if (s.bones.back()<0 || size_t(s.bones.back())>=bones) return false;
            }
            out.sections.push_back(std::move(s));
        }
        if (!r.good || r.at!=text.size() || out.mesh!=mesh || out.bones.empty()) return false;
        rig=std::move(out);
        return true;
    } catch (...) {return false;}
}
}
