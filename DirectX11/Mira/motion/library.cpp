// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#include "library.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>

namespace mira::motion {
namespace fs=std::filesystem;
namespace {
constexpr size_t maxIniBytes=16384;
std::string utf8(const fs::path &path) {
    const auto text=path.u8string();
    return {reinterpret_cast<const char *>(text.data()),text.size()};
}
std::string trim(std::string_view s) {
    const auto first=s.find_first_not_of(" \t\r\n"),last=s.find_last_not_of(" \t\r\n");
    return first==s.npos?std::string{}:std::string(s.substr(first,last-first+1));
}
std::string lower(std::string s) {
    for (auto &c:s) if (c>='A' && c<='Z') c=char(c+32);
    return s;
}
// A plain file name in the folder itself, nothing that leads elsewhere.
bool local(const fs::path &folder,const std::string &name,fs::path &out) {
    const fs::path file(std::u8string_view(reinterpret_cast<const char8_t *>(name.data()),name.size()));
    if (name.empty() || file.has_root_path() || file.has_parent_path() || name=="." || name=="..") return false;
    std::error_code error;
    if (!fs::is_regular_file(folder/file,error)) return false;
    out=folder/file;
    return true;
}
bool contains(const std::string &text,std::initializer_list<std::string_view> words) {
    return std::any_of(words.begin(),words.end(),[&](std::string_view w) {return text.find(w)!=text.npos;});
}
// Files without a set.ini, told apart by their names.
void guess(const fs::path &folder,Set &out) {
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator it(folder,error),end;!error && it!=end && files.size()<256;it.increment(error))
        if (it->is_regular_file(error)) files.push_back(it->path());
    std::sort(files.begin(),files.end());
    for (const auto &file:files) {
        const auto stem=lower(utf8(file.stem())),kind=lower(utf8(file.extension()));
        if (kind==".vmd") {
            if (contains(stem,{"camera","cam_","_cam","カメラ","镜头","鏡頭","相机"})) {
                if (out.camera.empty()) out.camera=file;
            } else if (contains(stem,{"face","facial","morph","lip","表情","リップ","口型"})) {
                if (out.faces.size()<maxDancers) out.faces.push_back(file);
            } else if (out.motions.size()<maxDancers) out.motions.push_back(file);
        } else if (out.music.empty() && contains(kind,{".wav",".mp3",".m4a",".aac",".flac",".wma"})) out.music=file;
    }
}
}

bool read_set(const fs::path &folder,Set &out,std::string &problem) {
    out={};
    out.folder=folder;
    out.id=out.name=utf8(folder.filename());
    const auto ini=folder/"set.ini";
    std::error_code error;
    if (!fs::is_regular_file(ini,error)) {
        guess(folder,out);
        if (!out.motions.empty() || !out.camera.empty()) return true;
        problem=out.id+": no motion files";
        return false;
    }
    if (fs::file_size(ini,error)>maxIniBytes || error) {
        problem=out.id+": set.ini cannot be read";
        return false;
    }
    std::ifstream in(ini,std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in),{}};
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0,3);
    std::vector<fs::path> motions(maxDancers),faces(maxDancers);
    bool section{};
    for (size_t at=0;at<text.size();) {
        const auto end=std::min(text.find('\n',at),text.size());
        const auto line=trim(std::string_view(text).substr(at,end-at));
        at=end+1;
        if (line.empty() || line[0]==';' || line[0]=='#') continue;
        if (line[0]=='[') {section=lower(line)=="[set]";continue;}
        const auto split=line.find('=');
        if (!section || split==line.npos) continue;
        const auto key=lower(trim(std::string_view(line).substr(0,split))),value=trim(std::string_view(line).substr(split+1));
        const auto file=[&](fs::path &slot) {
            if (value.empty() || local(folder,value,slot)) return true;
            problem=out.id+": "+key+" names a missing file";
            return false;
        };
        const auto numbered=[&](std::string_view stem,std::vector<fs::path> &slots) -> int {
            if (!key.starts_with(stem)) return -1;
            const auto rest=std::string_view(key).substr(stem.size());
            const size_t index=rest.empty()?0:rest.size()==1 && rest[0]>='2' && rest[0]<char('1'+maxDancers)?size_t(rest[0]-'1'):maxDancers;
            return index<maxDancers?file(slots[index]):-1;
        };
        if (key=="name") {if (!value.empty()) out.name=value;}
        else if (key=="camera") {if (!file(out.camera)) return false;}
        else if (key=="music") {if (!file(out.music)) return false;}
        else if (key=="audio_offset") {
            double v{};
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),v);
            if (parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() || !std::isfinite(v) || std::abs(v)>3600) {
                problem=out.id+": audio_offset is not a number of seconds";
                return false;
            }
            out.audioOffset=v;
        } else if (const int motion=numbered("motion",motions);motion>=0) {if (!motion) return false;}
        else if (const int face=numbered("face",faces);face>=0) {if (!face) return false;}
    }
    // Dancers keep their numbers, so a gap ends the list.
    for (size_t i=0;i<maxDancers && !motions[i].empty();++i) {
        out.motions.push_back(motions[i]);
        out.faces.push_back(faces[i]);
    }
    if (!out.motions.empty() || !out.camera.empty()) return true;
    problem=out.id+": set.ini names neither a motion nor a camera";
    return false;
}

std::vector<Set> read_library(const fs::path &root,std::vector<std::string> &problems) {
    std::vector<Set> sets;
    std::error_code error;
    for (fs::directory_iterator it(root,error),end;!error && it!=end && sets.size()<maxSets;it.increment(error)) {
        if (!it->is_directory(error)) continue;
        if (it->path().filename().wstring().starts_with(L"DISABLED")) continue;
        Set set;
        std::string problem;
        if (read_set(it->path(),set,problem)) sets.push_back(std::move(set));
        else problems.push_back(std::move(problem));
    }
    // The order Explorer shows, so numbered folders count up.
    std::sort(sets.begin(),sets.end(),[](const Set &a,const Set &b) {
        const auto x=a.folder.filename().wstring(),y=b.folder.filename().wstring();
        const int order=CompareStringEx(LOCALE_NAME_INVARIANT,LINGUISTIC_IGNORECASE|SORT_DIGITSASNUMBERS,
            x.c_str(),-1,y.c_str(),-1,nullptr,nullptr,0);
        return order?order==CSTR_LESS_THAN:x<y;
    });
    return sets;
}
}
