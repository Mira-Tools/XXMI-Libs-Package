#include "settings.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <tuple>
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
bool spot(std::string_view text,motion::Spot &out) {
    std::array<float,4> v{};
    for (size_t i=0;i<v.size();++i) {
        const auto comma=text.find(',');
        const float most=i==1?motion::spotHeight:i==3?360:motion::spotRange;
        if ((comma==text.npos)!=(i+1==v.size()) || !number(trim(text.substr(0,comma)),-most,most,v[i])) return false;
        text.remove_prefix(comma==text.npos?text.size():comma+1);
    }
    out=motion::within({v[0],v[1],v[2],v[3]});
    return true;
}
// place for the stage, place1 and so on for the dancers, or -1.
int place_index(std::string_view key) {
    constexpr std::string_view stem="place";
    if (!key.starts_with(stem) || key.size()>stem.size()+1) return -1;
    const int n=key.size()==stem.size()?0:key.back()-'0';
    return n>=0 && n<=int(motion::maxCast) && (n || key.size()==stem.size())?n:-1;
}
}
bool set_option(Settings &s,std::string_view name,std::string_view value) {
    if (name=="loop") return flag(value,s.loop);
    if (name=="camera") return flag(value,s.camera);
    if (name=="music") return flag(value,s.music);
    if (name=="faces") return flag(value,s.faces);
    if (name=="guess_faces") return flag(value,s.guessFaces);
    if (name=="squad") return flag(value,s.squad);
    if (name=="legs") return flag(value,s.legs);
    if (name=="stop_on_move") return flag(value,s.stopOnMove);
    if (name=="volume") return number(value,0,1,s.volume);
    if (name=="game_volume") return number(value,0,1,s.gameVolume);
    if (name=="fade") return number(value,0,5,s.fade);
    if (name=="speed") return number(value,.25f,2,s.speed);
    if (name=="audio_offset") return number(value,-2000,2000,s.audioOffset);
    if (name=="stride") return number(value,0,2,s.stride);
    if (name=="spacing") return number(value,.25f,4,s.spacing);
    if (name=="blend") return number(value,0,2,s.blend);
    if (name=="camera_distance") return number(value,.25f,4,s.cameraDistance);
    if (name=="camera_height") return number(value,-2,2,s.cameraHeight);
    if (name=="camera_fov") return number(value,-60,60,s.cameraFov);
    if (name=="cloth") {
        if (value=="live") s.cloth=rig::Cloth::Live;
        else if (value=="stable") s.cloth=rig::Cloth::Stable;
        else if (value=="frozen") s.cloth=rig::Cloth::Frozen;
        else if (value=="swing") s.cloth=rig::Cloth::Swing;
        else return false;
        return true;
    }
    return false;
}
std::string describe(const Settings &s) {
    std::string out;
    const auto add=[&](const char *name,const std::string &value) {out+=(out.empty()?"\"":",\"")+std::string(name)+"\":"+value;};
    const auto flag=[&](const char *name,bool on) {add(name,on?"true":"false");};
    const auto number=[&](const char *name,float v) {
        char t[32];
        add(name,{t,size_t(snprintf(t,sizeof t,"%.6g",v))});
    };
    flag("loop",s.loop);flag("camera",s.camera);flag("music",s.music);flag("faces",s.faces);flag("guess_faces",s.guessFaces);flag("squad",s.squad);
    flag("legs",s.legs);flag("stop_on_move",s.stopOnMove);
    number("volume",s.volume);number("game_volume",s.gameVolume);number("speed",s.speed);number("audio_offset",s.audioOffset);
    number("stride",s.stride);number("spacing",s.spacing);number("blend",s.blend);number("fade",s.fade);
    number("camera_distance",s.cameraDistance);number("camera_height",s.cameraHeight);number("camera_fov",s.cameraFov);
    add("cloth",s.cloth==rig::Cloth::Live?"\"live\"":s.cloth==rig::Cloth::Stable?"\"stable\"":s.cloth==rig::Cloth::Swing?"\"swing\"":"\"frozen\"");
    return out;
}
Settings parse_settings(std::string_view text,int (*key)(std::string_view)) {
    Settings invalid;
    invalid.valid=false;
    if (text.size()>maxBytes || text.find('\0')!=text.npos) return invalid;
    unsigned number{};
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool section{};
    std::vector<std::string_view> seen;
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        invalid.line=++number;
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
        } else if (const int who=place_index(name);who>=0) {
            if (!spot(value,s.places[size_t(who)])) return invalid;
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
    invalid.line=0;
    return section?s:invalid;
}
std::string with_places(std::string_view text,const Places &places) {
    const std::string end=text.find("\r\n")!=text.npos || text.empty()?"\r\n":"\n";
    std::string out;
    std::array<bool,std::tuple_size_v<Places>> done{};
    const auto line=[&](size_t i) {
        const auto &p=places[i];
        done[i]=true;
        if (p==motion::Spot{}) return;
        char buffer[96];
        const int n=snprintf(buffer,sizeof buffer,"%.3f,%.3f,%.3f,%.1f",p.x,p.y,p.z,p.turn);
        out+="place"+(i?std::to_string(i):std::string{})+"="+std::string(buffer,size_t(n))+end;
    };
    bool section{};
    while (!text.empty()) {
        const auto stop=text.find('\n');
        const auto whole=text.substr(0,stop==text.npos?text.size():stop+1);
        text.remove_prefix(whole.size());
        const auto content=trim(whole.substr(0,whole.find('\n')));
        const auto eq=content.find('=');
        const int who=section && eq!=content.npos?place_index(trim(content.substr(0,eq))):-1;
        section|=content.ends_with("[stage]");
        if (who<0) out+=whole;
        else if (!done[size_t(who)]) line(size_t(who));
    }
    if (!out.empty() && out.back()!='\n') out+=end;
    if (!section) out+="[stage]"+end;
    for (size_t i=0;i<done.size();++i) if (!done[i]) line(i);
    return out;
}
bool save_places(const std::filesystem::path &folder,const Places &places,int (*key)(std::string_view)) noexcept {
    try {
        const auto path=folder/"mira-stage.ini",fresh=folder/"mira-stage.ini.tmp";
        std::string text;
        std::error_code error;
        if (std::filesystem::exists(path,error)) {
            std::ifstream in(path,std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in),{});
            if (!in || !parse_settings(text,key).valid) return false;
        }
        // Without a file the stage is off, and it stays so until somebody asks for it.
        else text="[stage]\r\nenabled=off\r\n";
        text=with_places(text,places);
        {
            std::ofstream out(fresh,std::ios::binary);
            if (!(out<<text).flush()) return false;
        }
        // Either the old file or the whole new one.
        return MoveFileExW(fresh.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
    } catch (...) {return false;}
}
Settings read_settings(const std::filesystem::path &folder,const Settings &previous,int (*key)(std::string_view)) noexcept {
    unsigned line{};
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
        line=next.line;
    } catch (...) {}
    auto kept=previous;
    kept.valid=false;
    kept.line=line;
    return kept;
}
}
