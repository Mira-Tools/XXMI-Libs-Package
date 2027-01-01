// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "vmd.h"
#include <windows.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace mira::motion {
namespace {
constexpr size_t boneBytes=111,morphBytes=23,cameraBytes=61,lightBytes=28,shadowBytes=9,ikNameBytes=21;

// Names are Shift-JIS, padded with zeros or, in some exporters, garbage
// after the terminator.
std::string name(const std::byte *at,size_t size) {
    const auto text=reinterpret_cast<const char *>(at);
    const int length=int(strnlen(text,size));
    if (!length) return {};
    wchar_t wide[64];
    const int count=MultiByteToWideChar(932,0,text,length,wide,int(std::size(wide)));
    char utf8[256];
    const int bytes=WideCharToMultiByte(CP_UTF8,0,wide,count,utf8,int(std::size(utf8)),nullptr,nullptr);
    return {utf8,size_t(std::max(bytes,0))};
}

class Reader {
    std::span<const std::byte> rest;
public:
    explicit Reader(std::span<const std::byte> bytes):rest(bytes) {}
    size_t left() const {return rest.size();}
    const std::byte *take(size_t size) {
        if (size>rest.size()) throw std::runtime_error("truncated motion file");
        const auto at=rest.data();
        rest=rest.subspan(size);
        return at;
    }
    template<class T> T value() {
        T v;
        std::memcpy(&v,take(sizeof v),sizeof v);
        return v;
    }
    // The record count of a section, or false when the file ends first.
    bool count(size_t record,uint32_t &n) {
        if (rest.size()<4) return false;
        n=value<uint32_t>();
        return n<=rest.size()/record;
    }
};
template<class T> T at(const std::byte *p,size_t offset) {
    T v;
    std::memcpy(&v,p+offset,sizeof v);
    return v;
}
bool finite(Vec3 v) {return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);}
uint8_t control(const std::byte *p,size_t offset) {return std::min<uint8_t>(at<uint8_t>(p,offset),127);}

template<class T> void settle(Track<T> &track) {
    auto &keys=track.keys;
    std::stable_sort(keys.begin(),keys.end(),[](const T &a,const T &b) {return a.frame<b.frame;});
    size_t kept=0;
    for (size_t i=0;i<keys.size();++i) {
        if (i+1<keys.size() && keys[i+1].frame==keys[i].frame) continue;
        if (kept!=i) keys[kept]=keys[i];
        ++kept;
    }
    keys.resize(kept);
    keys.shrink_to_fit();
}
float mix(float a,float b,float t) {return a+(b-a)*t;}
}

float Curve::at(float ratio) const {
    if (!(ratio>0)) return 0;
    if (ratio>=1) return 1;
    if (linear()) return ratio;
    const float ax=x1/127.f,bx=x2/127.f,ay=y1/127.f,by=y2/127.f;
    const auto bezier=[](float a,float b,float t) {
        const float u=1-t;
        return 3*u*u*t*a+3*u*t*t*b+t*t*t;
    };
    // x is monotonic over t because both inner points lie within [0,1].
    float low=0,high=1,t=ratio;
    for (int i=0;i<24;++i) {
        const float x=bezier(ax,bx,t);
        if (std::abs(x-ratio)<1e-6f) break;
        (x<ratio?low:high)=t;
        t=(low+high)*.5f;
    }
    return bezier(ay,by,t);
}

template<class T> size_t Track<T>::find(double frame) const {
    const auto next=std::upper_bound(keys.begin(),keys.end(),frame,
        [](double f,const T &key) {return f<double(key.frame);});
    return next==keys.begin()?0:size_t(next-keys.begin())-1;
}

namespace {
// The two keys around a frame and the time ratio between them. The ratio
// is zero outside the track.
template<class T> float between(const Track<T> &track,double frame,size_t &a,size_t &b) {
    a=b=track.find(frame);
    const auto &keys=track.keys;
    if (a+1>=keys.size() || frame<=double(keys[a].frame)) return 0;
    b=a+1;
    return float((frame-keys[a].frame)/(double(keys[b].frame)-keys[a].frame));
}
}

Transform sample(const Track<BoneKey> &track,double frame) {
    if (track.empty()) return {};
    size_t i,j;
    const float t=between(track,frame,i,j);
    const auto &a=track.keys[i],&b=track.keys[j];
    if (i==j) return {a.position,a.rotation};
    const auto &c=b.curves; // the arriving key owns the curve
    return {{mix(a.position.x,b.position.x,c[0].at(t)),mix(a.position.y,b.position.y,c[1].at(t)),
             mix(a.position.z,b.position.z,c[2].at(t))},math::slerp(a.rotation,b.rotation,c[3].at(t))};
}
float sample(const Track<MorphKey> &track,double frame) {
    if (track.empty()) return 0;
    size_t i,j;
    const float t=between(track,frame,i,j);
    return mix(track.keys[i].weight,track.keys[j].weight,t);
}
CameraSample sample(const Track<CameraKey> &track,double frame) {
    if (track.empty()) return {};
    size_t i,j;
    const float t=between(track,frame,i,j);
    const auto &a=track.keys[i],&b=track.keys[j];
    if (i==j || b.cut) return {a.distance,a.target,a.angles,a.fov,a.orthographic};
    const auto &c=b.curves;
    const float r=c[3].at(t);
    return {mix(a.distance,b.distance,c[4].at(t)),
            {mix(a.target.x,b.target.x,c[0].at(t)),mix(a.target.y,b.target.y,c[1].at(t)),mix(a.target.z,b.target.z,c[2].at(t))},
            {mix(a.angles.x,b.angles.x,r),mix(a.angles.y,b.angles.y,r),mix(a.angles.z,b.angles.z,r)},
            mix(a.fov,b.fov,c[5].at(t)),a.orthographic};
}
bool sample(const Track<IkKey> &track,double frame) {
    // Before its first key a chain keeps the default, which is on.
    if (track.empty() || frame<double(track.keys.front().frame)) return true;
    return track.keys[track.find(frame)].enabled;
}

// The editor marks a cut with keys on neighbouring frames. A camera baked
// key by key has nothing but such keys, so a cut must also stand out from
// the motion around it.
static void mark_cuts(std::vector<CameraKey> &keys) {
    struct Step {float move{},turn{};};
    const auto eye=[](const CameraKey &k) {
        constexpr float degrees=180/math::pi;
        const auto turn=math::euler(-k.angles.x*degrees,-k.angles.y*degrees,-k.angles.z*degrees);
        return Transform{k.target+rotate(turn,{0,0,k.distance}),turn};
    };
    // Per frame, in units and degrees.
    const auto step=[&](size_t i) {
        const auto a=eye(keys[i-1]),b=eye(keys[i]);
        const float frames=float(keys[i].frame-keys[i-1].frame);
        const float turn=2*std::acos(std::clamp(std::abs(dot(a.rotation,b.rotation)),0.f,1.f))*180/math::pi;
        return Step{math::distance(a.position,b.position)/frames,turn/frames};
    };
    for (size_t i=1;i<keys.size();++i) {
        if (keys[i].frame-keys[i-1].frame!=1) continue;
        const auto here=step(i),before=i>1?step(i-1):Step{},after=i+1<keys.size()?step(i+1):Step{};
        // 15 cm at the usual scale.
        keys[i].cut=(here.move>1.9f && here.move>5*std::max(before.move,after.move)) ||
                    (here.turn>5 && here.turn>5*std::max(before.turn,after.turn));
    }
}

Vmd parse_vmd(std::span<const std::byte> bytes) {
    Reader in(bytes);
    Vmd out;
    const auto magic=reinterpret_cast<const char *>(in.take(30));
    const std::string_view header(magic,strnlen(magic,30));
    if (header=="Vocaloid Motion Data 0002") out.model=name(in.take(20),20);
    else if (header=="Vocaloid Motion Data file") out.model=name(in.take(10),10);
    else throw std::runtime_error("not a VMD motion file");
    const auto last=[&](uint32_t frame) {out.last=std::max(out.last,frame);};
    uint32_t n{};
    if (!in.count(boneBytes,n)) throw std::runtime_error("truncated bone motion");
    for (;n;--n) {
        const auto p=in.take(boneBytes);
        BoneKey key;
        key.frame=at<uint32_t>(p,15);
        key.position=at<Vec3>(p,19);
        key.rotation=at<Quat>(p,31);
        const float length=dot(key.rotation,key.rotation);
        if (!finite(key.position) || !std::isfinite(length)) {++out.discarded;continue;}
        key.rotation=math::normalize(key.rotation);
        // The editor reuses bytes 2 and 3 of the first row for a physics
        // switch. The second row repeats the values one place to the left.
        const auto c=p+47;
        // Some exporters leave everything after the first row at zero.
        const bool repeated=std::any_of(c+16,c+64,[](std::byte b) {return b!=std::byte{};});
        for (size_t i=0;i<4;++i) {
            const size_t row=i<2 || !repeated?i:15+i;
            key.curves[i]={control(c,row),control(c,4+i),control(c,8+i),control(c,12+i)};
        }
        last(key.frame);
        out.bones[name(p,15)].keys.push_back(key);
    }
    if (!in.count(morphBytes,n)) {
        out.cut=in.left()!=0;
        n=0;
        in.take(in.left());
    }
    for (;n;--n) {
        const auto p=in.take(morphBytes);
        const MorphKey key{at<uint32_t>(p,15),at<float>(p,19)};
        if (!std::isfinite(key.weight)) {++out.discarded;continue;}
        last(key.frame);
        out.morphs[name(p,15)].keys.push_back(key);
    }
    // Everything from here on is missing in some files.
    bool open=true;
    const auto section=[&](size_t record) {
        if (!open || !in.left()) return open=false;
        if (in.count(record,n)) return true;
        out.cut=true;
        return open=false;
    };
    if (section(cameraBytes)) for (;n;--n) {
        const auto p=in.take(cameraBytes);
        CameraKey key;
        key.frame=at<uint32_t>(p,0);
        key.distance=at<float>(p,4);
        key.target=at<Vec3>(p,8);
        key.angles=at<Vec3>(p,20);
        for (size_t i=0;i<6;++i) {
            const size_t c=32+4*i; // x1, x2, y1, y2
            key.curves[i]={control(p,c),control(p,c+2),control(p,c+1),control(p,c+3)};
        }
        key.fov=float(at<uint32_t>(p,56));
        key.orthographic=at<uint8_t>(p,60)!=0;
        if (!std::isfinite(key.distance) || !finite(key.target) || !finite(key.angles)) {++out.discarded;continue;}
        last(key.frame);
        out.camera.keys.push_back(key);
    }
    if (section(lightBytes)) in.take(size_t(n)*lightBytes);
    if (section(shadowBytes)) in.take(size_t(n)*shadowBytes);
    if (section(9)) for (;n && open;--n) {
        if (in.left()<9) {out.cut=true;break;}
        const auto p=in.take(9);
        const auto frame=at<uint32_t>(p,0),chains=at<uint32_t>(p,5);
        if (chains>in.left()/ikNameBytes) {out.cut=true;break;}
        for (uint32_t i=0;i<chains;++i) {
            const auto q=in.take(ikNameBytes);
            out.ik[name(q,20)].keys.push_back({frame,at<uint8_t>(q,20)!=0});
        }
        last(frame);
    }
    for (auto &[_,track]:out.bones) settle(track);
    for (auto &[_,track]:out.morphs) settle(track);
    for (auto &[_,track]:out.ik) settle(track);
    settle(out.camera);
    mark_cuts(out.camera.keys);
    return out;
}

Vmd read_vmd(const std::filesystem::path &path) {
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    if (error) throw std::runtime_error("motion file not found");
    if (size>maxVmdBytes) throw std::runtime_error("motion file too large");
    std::vector<std::byte> bytes{size_t(size)};
    std::FILE *opened{};
    _wfopen_s(&opened,path.c_str(),L"rb");
    const std::unique_ptr<std::FILE,decltype([](std::FILE *f) {std::fclose(f);})> file(opened);
    if (!file || std::fread(bytes.data(),1,bytes.size(),file.get())!=bytes.size())
        throw std::runtime_error("motion file could not be read");
    return parse_vmd(bytes);
}

template struct Track<BoneKey>;
template struct Track<MorphKey>;
template struct Track<CameraKey>;
template struct Track<IkKey>;
}
