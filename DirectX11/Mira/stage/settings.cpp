#include "settings.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <vector>

namespace mira::stage {
namespace {
constexpr size_t maxBytes=8192;
std::string_view trim(std::string_view s) {
    const auto start=s.find_first_not_of(" \t\r");
    return start==s.npos?std::string_view{}:s.substr(start,s.find_last_not_of(" \t\r")-start+1);
}
bool number(std::string_view text,float low,float high,float &out) {
    float value{};
    const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),value);
    if (ec!=std::errc{} || end!=text.data()+text.size() || !(value>=low && value<=high)) return false;
    out=value;
    return true;
}
bool flag(std::string_view text,bool &out) {
    if (text!="on" && text!="off" && text!="1" && text!="0") return false;
    out=text=="on" || text=="1";
    return true;
}
}
bool set_option(Settings &s,std::string_view name,std::string_view value) {
    if (name=="loop") return flag(value,s.loop);
    if (name=="camera") return flag(value,s.camera);
    if (name=="music") return flag(value,s.music);
    if (name=="faces") return flag(value,s.faces);
    if (name=="squad") return flag(value,s.squad);
    if (name=="legs") return flag(value,s.legs);
    if (name=="stop_on_move") return flag(value,s.stopOnMove);
    if (name=="volume") return number(value,0,1,s.volume);
    if (name=="fade") return number(value,0,5,s.fade);
    if (name=="camera_distance") return number(value,.25f,4,s.cameraDistance);
    if (name=="camera_height") return number(value,-2,2,s.cameraHeight);
    if (name=="camera_fov") return number(value,-60,60,s.cameraFov);
    if (name=="cloth") {
        if (value=="live") s.cloth=rig::Cloth::Live;
        else if (value=="stable") s.cloth=rig::Cloth::Stable;
        else if (value=="frozen") s.cloth=rig::Cloth::Frozen;
        else return false;
        return true;
    }
    return false;
}
Settings parse_settings(std::string_view text,int (*key)(std::string_view)) {
    Settings invalid;
    invalid.valid=false;
    if (text.size()>maxBytes || text.find('\0')!=text.npos) return invalid;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool section{};
    std::vector<std::string_view> seen;
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (!section && line=="[stage]") {section=true;continue;}
        const auto eq=line.find('=');
        if (!section || eq==line.npos) return invalid;
        const auto name=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
        if (std::find(seen.begin(),seen.end(),name)!=seen.end()) return invalid;
        seen.push_back(name);
        if (name=="enabled") {if (!flag(value,s.enabled)) return invalid;}
        else if (name=="folder") {
            // A single folder name, so nothing outside the runtime is read.
            if (value.empty() || value=="." || value==".." || value.find_first_of("\\/:*?\"<>|")!=value.npos) return invalid;
            s.folder=value;
        } else if (!set_option(s,name,value)) {
            const auto it=std::find(std::begin(keyNames),std::end(keyNames),name);
            if (it==std::end(keyNames)) return invalid;
            const auto i=size_t(it-std::begin(keyNames));
            if (value=="off") continue;
            s.keys[i]=key?key(value):0;
            s.names[i]=value;
            if (!s.keys[i] || std::count(s.keys.begin(),s.keys.end(),s.keys[i])!=1) return invalid;
        }
    }
    return section?s:invalid;
}
Settings read_settings(const std::filesystem::path &folder,const Settings &previous,int (*key)(std::string_view)) noexcept {
    try {
        const auto path=folder/"mira-stage.ini";
        std::error_code error;
        if (!std::filesystem::exists(path,error)) return {};
        std::ifstream in(path,std::ios::binary);
        std::string text(maxBytes+1,'\0');
        in.read(text.data(),std::streamsize(text.size()));
        text.resize(size_t(in.gcount()));
        auto next=parse_settings(text,key);
        if (next.valid) return next;
    } catch (...) {}
    auto kept=previous;
    kept.valid=false;
    return kept;
}
}
