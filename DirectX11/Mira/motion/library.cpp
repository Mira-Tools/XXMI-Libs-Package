// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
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
constexpr size_t maxIniBytes=32768,maxContacts=64;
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
// A finite number within a range.
bool number(std::string_view text,double low,double high,double &out) {
    double v{};
    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),v);
    if (parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !(v>=low && v<=high)) return false;
    out=v;
    return true;
}
template<size_t N> bool numbers(std::string_view text,double most,std::array<float,N> &out) {
    for (size_t i=0;i<N;++i) {
        const auto comma=text.find(',');
        double v{};
        if ((comma==text.npos)!=(i+1==N) || !number(trim(text.substr(0,comma)),-most,most,v)) return false;
        out[i]=float(v);
        text.remove_prefix(comma==text.npos?text.size():comma+1);
    }
    return true;
}
// One setting of a [contact...] section.
bool contact_setting(Contact &c,const std::string &key,const std::string &value) {
    double v{};
    if (key=="dancer") {
        if (!number(value,1,double(maxCast),v) || v!=std::floor(v)) return false;
        c.dancer=int(v);
    } else if (key=="hand") {
        if (value!="left" && value!="right") return false;
        c.left=value=="left";
    } else if (key=="to") {
        const auto colon=value.find(':');
        if (colon!=value.npos && (!number(trim(std::string_view(value).substr(0,colon)),1,double(maxCast),v) || v!=std::floor(v))) return false;
        c.other=colon==value.npos?0:int(v);
        c.bone=colon==value.npos?value:trim(std::string_view(value).substr(colon+1));
        c.stage=!c.other && c.bone=="stage";
        return !plain(c.bone).empty() && c.bone.size()<=128;
    } else if (key=="offset") {
        std::array<float,3> at;
        if (!numbers(value,10,at)) return false;
        c.offset={at[0],at[1],at[2]};
    } else if (key=="turn") {
        std::array<float,4> q;
        if (!numbers(value,1,q) || math::dot(Quat{q[0],q[1],q[2],q[3]},Quat{q[0],q[1],q[2],q[3]})<.25f) return false;
        c.turn=math::normalize({q[0],q[1],q[2],q[3]});
        c.turns=true;
    } else if (key=="from") {
        if (!number(value,0,36000,c.from)) return false;
    } else if (key=="until") {
        if (!number(value,0,36000,c.until)) return false;
    } else if (key=="fade_in" || key=="fade_out") {
        if (!number(value,0,60,v)) return false;
        (key=="fade_in"?c.in:c.out)=float(v);
    } else if (key=="weight") {
        if (!number(value,0,1,v)) return false;
        c.weight=float(v);
    } else return false;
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
// The model the motions were made for, where there is no doubt about it.
fs::path only_model(const fs::path &folder) {
    fs::path found;
    std::error_code error;
    size_t files=0;
    for (fs::directory_iterator it(folder,error),end;!error && it!=end && files<256;it.increment(error),++files)
        if (it->is_regular_file(error) && lower(utf8(it->path().extension()))==".pmx") {
            if (!found.empty()) return {};
            found=it->path();
        }
    return found;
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
        out.model=only_model(folder);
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
    bool section{},model{};
    // A wrong contact only leaves the hand where the motion has it.
    std::string contact;
    bool hand{},usable{};
    const auto close=[&] {
        if (contact.empty()) return;
        auto &c=out.contacts.back();
        if (!usable || !hand || c.bone.empty() || !(c.until>c.from)) {
            out.note+=(out.note.empty()?"":", ")+contact+" left out";
            out.contacts.pop_back();
        } else c.name=contact;
        contact.clear();
    };
    for (size_t at=0;at<text.size();) {
        const auto end=std::min(text.find('\n',at),text.size());
        const auto line=trim(std::string_view(text).substr(at,end-at));
        at=end+1;
        if (line.empty() || line[0]==';' || line[0]=='#') continue;
        if (line[0]=='[') {
            close();
            const auto name=lower(line);
            section=name=="[set]";
            if (name.starts_with("[contact") && name.ends_with(']') && out.contacts.size()<maxContacts) {
                contact=name.substr(1,name.size()-2);
                out.contacts.emplace_back();
                usable=true;
                hand=false;
            }
            continue;
        }
        const auto split=line.find('=');
        if (!contact.empty()) {
            const auto key=lower(trim(std::string_view(line).substr(0,split)));
            usable&=split!=line.npos && contact_setting(out.contacts.back(),key,trim(std::string_view(line).substr(split+1)));
            hand|=key=="hand";
            continue;
        }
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
        else if (key=="model") {if (!file(out.model)) return false;model=true;}
        else if (key=="audio_offset") {
            if (!number(value,-3600,3600,out.audioOffset)) {
                problem=out.id+": audio_offset is not a number of seconds";
                return false;
            }
        } else if (key=="volume") {
            double v{};
            if (!number(value,0,2,v)) {
                problem=out.id+": volume is not a number from 0 to 2";
                return false;
            }
            out.volume=float(v);
        } else if (key=="loop") {
            const auto state=lower(value);
            if (state!="on" && state!="off") {
                problem=out.id+": loop is neither on nor off";
                return false;
            }
            out.loop=state=="on";
        } else if (const int motion=numbered("motion",motions);motion>=0) {if (!motion) return false;}
        else if (const int face=numbered("face",faces);face>=0) {if (!face) return false;}
    }
    close();
    // An empty entry asks for the usual skeleton.
    if (!model) out.model=only_model(folder);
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
