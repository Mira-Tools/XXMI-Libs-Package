#include "faces.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>

namespace mira::stage {
namespace {
std::string_view trim(std::string_view s) {
    const auto start=s.find_first_not_of(" \t\r");
    return start==s.npos?std::string_view{}:s.substr(start,s.find_last_not_of(" \t\r")-start+1);
}
}
uint64_t face_key(const FaceBlock &b) {
    uint64_t h=0x6d6f7270686b6579;
    for (size_t i=0;i<128;++i) {
        if (i && b.places[i]<b.places[i-1]) return 0;
        h=(h^b.places[i])*0x9e3779b97f4a7c15;
        h^=h>>31;
    }
    if (b.places[0]!=0 || b.places[127]==0 || b.places[127]>50000000) return 0;
    for (const float w:b.weights) if (!std::isfinite(w) || std::abs(w)>100) return 0;
    return h;
}
uint32_t face_keys(const FaceBlock &b) {
    uint32_t n{};
    for (size_t i=0;i+1<128;++i) n+=b.places[i+1]>b.places[i];
    return n;
}

FaceMap parse_faces(std::string_view text,std::vector<std::string> &problems) {
    FaceMap map;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    std::vector<FaceMap::Use> *face{};
    for (size_t number=1;!text.empty();++number) {
        const auto end=text.find('\n');
        const auto line=trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        const auto complain=[&](const char *what) {problems.push_back("faces.ini, line "+std::to_string(number)+": "+what);};
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (line.front()=='[') {
            face=nullptr;
            auto name=line;
            uint64_t key{};
            if (!name.ends_with("]") || !name.starts_with("[face ")) {complain("a section is named [face <key>]");continue;}
            name=trim(name.substr(6,name.size()-7));
            const auto [stop,ec]=std::from_chars(name.data(),name.data()+name.size(),key,16);
            if (ec!=std::errc{} || stop!=name.data()+name.size() || !key) {complain("the key of a face is a hexadecimal number");continue;}
            face=&map.faces[key];
            continue;
        }
        const auto eq=line.find('=');
        if (eq==line.npos) {complain("expected expression = key");continue;}
        if (!face) {complain("belongs to no face");continue;}
        const auto morph=trim(line.substr(0,eq));
        auto rest=line.substr(eq+1);
        while (!rest.empty()) {
            const auto comma=rest.find(',');
            const auto item=trim(rest.substr(0,comma));
            rest.remove_prefix(comma==rest.npos?rest.size():comma+1);
            unsigned key{};
            float weight=1;
            auto [stop,ec]=std::from_chars(item.data(),item.data()+item.size(),key);
            bool good=ec==std::errc{} && key<128;
            const auto more=trim(item.substr(size_t(stop-item.data())));
            if (good && !more.empty()) {
                const auto [last,error]=std::from_chars(more.data(),more.data()+more.size(),weight);
                good=error==std::errc{} && last==more.data()+more.size() && std::abs(weight)<=10;
            }
            if (!good) {complain("expected a key from 0 to 127 and a weight");continue;}
            face->push_back({std::string(morph),uint8_t(key),weight});
        }
    }
    return map;
}

bool express(const FaceMap &map,uint64_t face,FaceBlock &block,const std::function<std::optional<float>(const std::string &)> &morph,float weight) {
    const auto it=map.faces.find(face);
    if (it==map.faces.end() || weight<=0) return false;
    float want[128]{};
    bool named[128]{};
    for (const auto &use:it->second) {
        const auto value=morph(use.morph);
        // An expression the motion never uses leaves its key at rest, so the game's own face does not shine through.
        const float v=value?*value*use.weight:0;
        auto &w=want[use.key];
        // Expressions that share a key do not add up.
        if (!named[use.key] || std::abs(v)>std::abs(w)) w=v;
        named[use.key]=true;
    }
    for (size_t i=0;i<128;++i) if (named[i]) block.weights[i]+=(want[i]-block.weights[i])*std::min(weight,1.f);
    return true;
}

namespace {
constexpr uint32_t watchFrames=600;     // after a request of a tool
constexpr uint32_t recentFrames=120;    // what counts as on screen
}
void Faces::load(const std::filesystem::path &folder,const std::function<void(const std::string &)> &log) {
    map={};
    std::ifstream in(folder/"faces.ini",std::ios::binary);
    if (!in) return;
    const std::string text{std::istreambuf_iterator<char>(in),{}};
    std::vector<std::string> problems;
    if (text.size()<(1u<<20)) map=parse_faces(text,problems);
    else problems.push_back("faces.ini is too large");
    log("Stage: expressions for "+std::to_string(map.faces.size())+" faces");
    for (const auto &p:problems) log("Stage: "+p);
}
bool Faces::frame(const Director &d) {
    clock=++now;
    bool tried;
    {
        std::lock_guard lock(guard);
        tried=!trials.empty();
    }
    const bool want=(d.playing() && d.settings().faces && !map.faces.empty()) || tried || until.load()>now;
    if (want!=active) {
        active=want;
        owners.clear();
        results.clear();
    }
    if (active && now%256==0) std::erase_if(results,[&](const auto &r) {return r.second+600<now;});
    return active;
}
bool Faces::dispatch(const Director &d,FaceBlock &block,const void *result) {
    const uint64_t face=face_key(block);
    if (!face) return false;
    results[result]=now;
    const auto given=block;
    bool changed{};
    // Nobody is matched to a face before a character with one danced for a moment. Until then it is the first dancer's.
    const auto owner=owners.find(result);
    if ((owner!=owners.end() || owners.empty()) && d.playing() && d.settings().faces) {
        const size_t part=owner!=owners.end()?owner->second:0;
        changed=express(map,face,block,[&](const std::string &name) {return d.morph(part,name);},d.presence());
    }
    std::lock_guard lock(guard);
    if (seen.size()>256) seen.clear();
    seen[face]={now,given};
    for (const auto &[key,value]:trials) if (key.first==face) {block.weights[key.second]=value;changed=true;}
    return changed;
}
void Faces::drawn(const Director &d,uint32_t actor,const void *buffer) {
    if (!results.count(buffer)) return;
    if (const auto part=d.part(actor)) owners[buffer]=*part;
}
Reply Faces::command(std::span<const std::string> words) {
    const Reply malformed{{},"malformed"};
    const auto parse=[](const std::string &w,auto &v,auto... base) {
        const auto [end,ec]=std::from_chars(w.data(),w.data()+w.size(),v,base...);
        return ec==std::errc{} && end==w.data()+w.size();
    };
    std::lock_guard lock(guard);
    if (words[0]=="face") {
        // face <key> <number> <weight> tries a shape key, face off ends all trials.
        if (words.size()==2 && words[1]=="off") {trials.clear();return {};}
        uint64_t face{};
        uint32_t key{};
        float weight{};
        if (words.size()!=4 || !parse(words[1],face,16) || !parse(words[2],key) || !parse(words[3],weight)) return malformed;
        if (key>127 || !(std::abs(weight)<=10)) return {{},"range"};
        trials[{face,key}]=weight;
        return {};
    }
    if (words.size()!=1) return malformed;
    // The first request starts the watch, the next one has something to tell.
    until=clock+watchFrames;
    std::string out="\"faces\":[";
    char text[96];
    bool first=true;
    for (const auto &[key,f]:seen) {
        if (f.frame+recentFrames<clock) continue;
        snprintf(text,sizeof text,"%s{\"face\":\"%016llx\",\"keys\":%u,\"weights\":{",first?"":",",static_cast<unsigned long long>(key),face_keys(f.block));
        out+=text;
        first=false;
        bool any=false;
        for (int i=0;i<128;++i) if (std::abs(f.block.weights[i])>.001f) {
            snprintf(text,sizeof text,"%s\"%d\":%.3f",any?",":"",i,f.block.weights[i]);
            out+=text;
            any=true;
        }
        out+="}}";
    }
    return {out+"]"};
}
}
