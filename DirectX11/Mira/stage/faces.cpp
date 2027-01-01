#include "faces.h"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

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

FaceMap parse_faces(std::string_view text,std::vector<std::string> &problems,std::string_view file) {
    FaceMap map;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    std::vector<FaceMap::Use> *face{};
    uint64_t which{};
    for (size_t number=1;!text.empty();++number) {
        const auto end=text.find('\n');
        const auto line=trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        const auto complain=[&](const char *what) {problems.push_back(std::string(file)+", line "+std::to_string(number)+": "+what);};
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (line.front()=='[') {
            face=nullptr;
            auto name=line;
            uint64_t key{};
            if (!name.ends_with("]") || !name.starts_with("[face ")) {complain("a section is named [face <key>]");continue;}
            name=trim(name.substr(6,name.size()-7));
            const auto [stop,ec]=std::from_chars(name.data(),name.data()+name.size(),key,16);
            if (ec!=std::errc{} || stop!=name.data()+name.size() || !key) {complain("the key of a face is a hexadecimal number");continue;}
            face=&map.faces[which=key];
            continue;
        }
        const auto eq=line.find('=');
        if (eq==line.npos) {complain("expected expression = key");continue;}
        if (!face) {complain("belongs to no face");continue;}
        const auto morph=trim(line.substr(0,eq));
        auto rest=line.substr(eq+1);
        if (trim(rest)=="off") {
            map.off[which].emplace(morph);
            continue;
        }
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
    // Two ways to close an eye, or two vowels, at once would go too far.
    float sum[3]{},most[128]{};
    for (const auto &use:it->second) if (use.share!=Exclusive::None) {
        const float v=std::abs(want[use.key]);
        if (most[use.key]>=v) continue; // counted under another name
        const float more=v-most[use.key];
        most[use.key]=v;
        if (use.share==Exclusive::Lips) sum[2]+=more;
        else {
            if (use.side!=Guess::Right) sum[0]+=more;
            if (use.side!=Guess::Left) sum[1]+=more;
        }
    }
    bool scaled[128]{};
    for (const auto &use:it->second) if (use.share!=Exclusive::None && !std::exchange(scaled[use.key],true)) {
        const float all=use.share==Exclusive::Lips?sum[2]:use.side==Guess::Left?sum[0]:use.side==Guess::Right?sum[1]:std::max(sum[0],sum[1]);
        if (all>1) want[use.key]/=all;
    }
    for (size_t i=0;i<128;++i) if (named[i]) block.weights[i]+=(want[i]-block.weights[i])*std::min(weight,1.f);
    return true;
}

namespace {
constexpr uint32_t watchFrames=600;     // after a request of a tool
constexpr uint32_t recentFrames=120;    // what counts as on screen
}
FaceShape decode(const FaceSource &s) {
    if (!s.vertices || !s.moves || !s.positions || (s.vertexSize!=2 && s.vertexSize!=4) || (s.moveSize!=2 && s.moveSize!=4) || s.positionStride<12)
        throw std::runtime_error("the shape keys have another form than expected");
    // Where this batch begins. The shader has it as a float.
    float first{};
    std::memcpy(&first,&s.block.rest[5],4);
    const size_t from=first>=0 && first<1e8f?size_t(first):0,count=s.block.places[127];
    if (!count || (from+count)*s.vertexSize>s.vertexBytes || (from+count)*6*s.moveSize>s.moveBytes) throw std::runtime_error("the shape keys do not fit their buffers");
    FaceShape out;
    out.right=s.right;out.front=s.front;out.head=s.head;
    std::copy(std::begin(s.block.places),std::end(s.block.places),out.places.begin());
    out.vertices.resize(count);
    out.moves.resize(count);
    const auto half=[](uint16_t h) {
        const uint32_t sign=uint32_t(h&0x8000)<<16,exponent=h>>10&31,rest=h&1023;
        if (!exponent) {const float v=float(rest)*5.9604645e-8f;return sign?-v:v;}
        if (exponent==31) return std::numeric_limits<float>::quiet_NaN();
        return std::bit_cast<float>(sign|(exponent+112)<<23|rest<<13);
    };
    for (size_t i=0;i<count;++i) {
        const auto *id=s.vertices+(from+i)*s.vertexSize,*move=s.moves+(from+i)*6*s.moveSize;
        if (s.vertexSize==4) std::memcpy(&out.vertices[i],id,4);
        else {uint16_t v;std::memcpy(&v,id,2);out.vertices[i]=v;}
        float v[3];
        for (int k=0;k<3;++k) if (s.moveSize==4) std::memcpy(&v[k],move+4*k,4);
        else {uint16_t h;std::memcpy(&h,move+2*k,2);v[k]=half(h);}
        out.moves[i]={v[0],v[1],v[2]};
    }
    const size_t vertices=s.positionBytes>s.positionOffset+12?(s.positionBytes-s.positionOffset-12)/s.positionStride+1:0;
    out.positions.resize(vertices);
    for (size_t i=0;i<vertices;++i) std::memcpy(&out.positions[i],s.positions+s.positionOffset+i*s.positionStride,12);
    return out;
}

namespace {
std::string hex(uint64_t v) {
    char text[20];
    snprintf(text,sizeof text,"%016llx",static_cast<unsigned long long>(v));
    return text;
}
std::string read_file(const std::filesystem::path &path) {
    std::ifstream in(path,std::ios::binary);
    return in?std::string(std::istreambuf_iterator<char>(in),{}):std::string{};
}
// Whether a file says anything about an expression, by whatever name.
bool names(const FaceMap &map,uint64_t face,std::string_view expression) {
    const auto same=same_expression(expression);
    const auto is=[&](std::string_view name) {return name==expression || std::find(same.begin(),same.end(),name)!=same.end();};
    if (const auto it=map.faces.find(face);it!=map.faces.end()) for (const auto &u:it->second) if (is(u.morph)) return true;
    if (const auto it=map.off.find(face);it!=map.off.end()) for (const auto &n:it->second) if (is(n)) return true;
    return false;
}
void add(std::vector<FaceMap::Use> &to,const std::string &expression,const std::vector<Guess::Key> &keys) {
    const auto same=same_expression(expression);
    for (const auto &k:keys) {
        if (same.empty()) to.push_back({expression,k.key,k.weight,exclusive(expression),k.side});
        for (const auto name:same) to.push_back({std::string(name),k.key,k.weight,exclusive(expression),k.side});
    }
}
}
void Faces::load(const std::filesystem::path &folder,const std::function<void(const std::string &)> &to) {
    log=to;
    std::vector<std::string> problems;
    const auto text=read_file(folder/"faces.ini");
    FaceMap hand;
    if (text.size()<(1u<<20)) hand=parse_faces(text,problems);
    else problems.push_back("faces.ini is too large");
    // Beside the runtime, as every other file that Mira writes.
    decisions=folder.parent_path()/"mira-faces.ini";
    auto chosen=parse_faces(read_file(decisions),problems,"mira-faces.ini");
    if (!text.empty()) log("Stage: expressions for "+std::to_string(hand.faces.size())+" faces");
    for (const auto &p:problems) log("Stage: "+p);
    {
        std::lock_guard lock(guard);
        map=std::move(hand);
        decided=std::move(chosen);
        // A face that could not be read is worth another look.
        std::erase_if(known,[](const auto &k) {return !k.second.problem.empty();});
    }
    std::erase_if(asked,[&](const auto &a) {return !known.contains(a.first);});
    merge();
}
// What counts for each face: the file first, then what a tool decided, then the guesses that are sure enough.
void Faces::merge() {
    std::lock_guard lock(guard);
    used=map;
    std::set<uint64_t> faces;
    for (const auto &[face,_]:decided.faces) faces.insert(face);
    for (const auto &[face,_]:known) faces.insert(face);
    for (const uint64_t face:faces) {
        auto &to=used.faces[face];
        std::set<uint8_t> taken;
        for (const auto &u:to) taken.insert(u.key);
        const auto guessed=known.find(face);
        if (const auto it=decided.faces.find(face);it!=decided.faces.end()) {
            std::map<std::string,std::vector<Guess::Key>> chosen;
            for (const auto &u:it->second) if (!names(map,face,u.morph)) chosen[u.morph].push_back({u.key,u.weight});
            for (auto &[name,keys]:chosen) {
                // One a side goes left, then right, as a guess has them.
                if (keys.size()==2) {keys[0].side=Guess::Left;keys[1].side=Guess::Right;}
                add(to,name,keys);
            }
        }
        if (guessed!=known.end()) for (const auto &g:guessed->second.guesses) {
            if (g.confidence<sureEnough || names(map,face,g.expression) || names(decided,face,g.expression)) continue;
            if (std::any_of(g.keys.begin(),g.keys.end(),[&](const Guess::Key &k) {return taken.contains(k.key);})) continue;
            add(to,g.expression,g.keys);
        }
        if (to.empty()) used.faces.erase(face);
    }
}
std::string Faces::told(uint64_t face) const {
    const auto it=known.find(face);
    if (it==known.end()) return {};
    if (!it->second.problem.empty()) return "Stage: face "+hex(face)+" is not understood, "+it->second.problem;
    std::string sure,unsure;
    for (const auto &g:it->second.guesses) {
        auto &to=g.confidence>=sureEnough?sure:unsure;
        to+=(to.empty()?"":", ")+g.expression+" "+std::to_string(int(g.confidence*100+.5f))+"%";
    }
    return "Stage: face "+hex(face)+" shows "+(sure.empty()?"no expression that is clear":sure)+(unsure.empty()?"":"; not sure of "+unsure);
}
void Faces::study(Director &d,uint64_t face,std::function<FaceShape()> read) {
    d.background([this,face,read=std::move(read)] {
        Known k;
        try {k.guesses=guess_expressions(read());}
        catch (const std::exception &e) {k.problem=e.what();}
        std::lock_guard lock(guard);
        known[face]=std::move(k);
        news=true;
    });
}
void Faces::forget(uint64_t face) {if (const auto it=asked.find(face);it!=asked.end() && it->second<3) it->second=-it->second;}
bool Faces::frame(const Director &d) {
    clock=++now;
    bool tried;
    {
        std::lock_guard lock(guard);
        tried=!trials.empty();
    }
    if (news.exchange(false)) {
        merge();
        std::lock_guard lock(guard);
        for (auto &[face,k]:known) if (!std::exchange(k.told,true)) log(told(face));
    }
    if (held!=d.posing()) {
        held=!held;
        kept.clear();
    }
    const bool guess=d.sings() && d.settings().guessFaces;
    const bool want=(d.playing() && d.settings().faces && (guess || !map.faces.empty() || !decided.faces.empty())) || tried || until.load()>now || held;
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
    wish=0;
    if (!face) return false;
    results[result]=now;
    const auto given=block;
    bool changed{};
    // Nobody is matched to a face before a character with one danced for a moment. Until then it is the first dancer's.
    const auto owner=owners.find(result);
    // Only the faces of dancers are worth a look at what their keys do.
    if (owner!=owners.end() && d.sings() && d.settings().guessFaces && d.settings().faces) if (auto &times=asked[face];times<=0) {
        times=1-times;
        wish=face;
    }
    if ((owner!=owners.end() || owners.empty()) && d.playing() && d.settings().faces) {
        const size_t part=owner!=owners.end()?owner->second:0;
        // A motion without expressions leaves the face to the game where nobody said otherwise.
        changed=express(d.sings() && d.settings().guessFaces?used:map,face,block,[&](const std::string &name) {return d.morph(part,name);},d.presence());
    }
    std::lock_guard lock(guard);
    if (seen.size()>256) seen.clear();
    seen[face]={now,given};
    for (const auto &[key,value]:trials) if (key.first==face) {block.weights[key.second]=value;changed=true;}
    if (held) {
        // As it was shown first.
        auto [it,first]=kept.try_emplace({result,face});
        if (first) std::copy(std::begin(block.weights),std::end(block.weights),it->second.begin());
        else {
            std::copy(it->second.begin(),it->second.end(),std::begin(block.weights));
            changed=true;
        }
    }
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
    if (words[0]=="face" && words.size()>1 && (words[1]=="accept" || words[1]=="reject" || words[1]=="forget")) return decide(words);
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
        out+="}";
        if (const auto k=known.find(key);k!=known.end()) {
            out+=",\"guesses\":[";
            for (size_t i=0;i<k->second.guesses.size();++i) {
                const auto &g=k->second.guesses[i];
                const auto off=[&](const FaceMap &m) {
                    const auto it=m.off.find(key);
                    return it!=m.off.end() && it->second.contains(g.expression);
                };
                const char *by=names(map,key,g.expression)?"file":off(decided)?"rejected":names(decided,key,g.expression)?"accepted":"guess";
                const bool counts=!strcmp(by,"accepted") || (!strcmp(by,"guess") && g.confidence>=sureEnough);
                snprintf(text,sizeof text,",\"confidence\":%.2f,\"used\":%s,\"by\":\"%s\",\"keys\":{",g.confidence,counts?"true":"false",by);
                out+=(i?",{\"expression\":":"{\"expression\":")+json_string(g.expression)+text;
                for (size_t n=0;n<g.keys.size();++n) {
                    snprintf(text,sizeof text,"%s\"%d\":%.3g",n?",":"",g.keys[n].key,g.keys[n].weight);
                    out+=text;
                }
                out+="}}";
            }
            out+="],\"problem\":"+(k->second.problem.empty()?std::string("null"):json_string(k->second.problem));
        }
        out+="}";
    }
    return {out+"]"};
}
// face accept|reject <key> <expression>, face forget <key> [<expression>]. Under guard.
Reply Faces::decide(std::span<const std::string> words) {
    uint64_t face{};
    const bool forget=words[1]=="forget";
    if (words.size()<3 || words.size()>4 || (words.size()==3 && !forget)) return {{},"malformed"};
    const auto [end,ec]=std::from_chars(words[2].data(),words[2].data()+words[2].size(),face,16);
    if (ec!=std::errc{} || end!=words[2].data()+words[2].size() || !face) return {{},"malformed"};
    if (decisions.empty()) return {{},"not_ready"};
    const std::string name=words.size()==4?words[3]:std::string{};
    const auto drop=[&](FaceMap &m) {
        if (name.empty()) {m.faces.erase(face);m.off.erase(face);return;}
        if (const auto it=m.faces.find(face);it!=m.faces.end()) std::erase_if(it->second,[&](const auto &u) {return u.morph==name;});
        if (const auto it=m.off.find(face);it!=m.off.end()) it->second.erase(name);
    };
    auto next=decided;
    if (forget) drop(next);
    else {
        const auto it=known.find(face);
        if (it==known.end()) return {{},"not_found"};
        const auto g=std::find_if(it->second.guesses.begin(),it->second.guesses.end(),[&](const Guess &q) {return q.expression==name;});
        if (g==it->second.guesses.end()) return {{},"not_found"};
        drop(next);
        if (words[1]=="reject") next.off[face].insert(name);
        else for (const auto &k:g->keys) next.faces[face].push_back({name,k.key,k.weight});
    }
    std::set<uint64_t> faces;
    for (const auto &[key,uses]:next.faces) if (!uses.empty()) faces.insert(key);
    for (const auto &[key,off]:next.off) if (!off.empty()) faces.insert(key);
    std::string text="; What was decided about guessed expressions. faces.ini among the performances counts for more.\n";
    for (const uint64_t key:faces) {
        text+="[face "+hex(key)+"]\n";
        std::map<std::string,std::string> lines;
        if (const auto it=next.faces.find(key);it!=next.faces.end()) for (const auto &u:it->second) {
            auto &line=lines[u.morph];
            char item[48];
            snprintf(item,sizeof item,u.weight==1?"%s%d":"%s%d %.3g",line.empty()?"":", ",u.key,u.weight);
            line+=item;
        }
        if (const auto it=next.off.find(key);it!=next.off.end()) for (const auto &n:it->second) lines[n]="off";
        for (const auto &[n,line]:lines) text+=n+" = "+line+"\n";
    }
    std::ofstream out(decisions,std::ios::binary);
    if (!(out<<text).flush()) return {{},"failed"};
    decided=std::move(next);
    news=true;
    return {};
}
}
