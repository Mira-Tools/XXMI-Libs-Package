#include "director.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace mira::stage {
namespace {
// The height of the head joint of the model most motions are made on, in MMD units. Camera work is measured against it.
constexpr float headUnits=15.255f;
constexpr double musicPatience=3;   // seconds the clock waits for a soundtrack that is being opened
constexpr double castPatience=60;   // seconds a request waits for a character that can dance
constexpr double losePatience=4;    // seconds a performance goes on with nobody on screen
constexpr double handOver=1;        // seconds before somebody else takes over
constexpr float walked=30;          // centimetres the character may move before the dance ends
std::string number(double v,const char *format="%.2f") {
    char t[48];
    snprintf(t,sizeof t,format,std::isfinite(v)?v:0.);
    return t;
}
template<class T> bool parse(std::string_view text,T &v) {
    const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),v);
    return ec==std::errc{} && end==text.data()+text.size();
}
float smooth(float t) {t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);}
Vec3 row(const float (&world)[16],int r) {return {world[4*r],world[4*r+1],world[4*r+2]};}
Vec3 unit(Vec3 v) {const float l=std::sqrt(dot(v,v));return l>1e-6f?v*(1/l):Vec3{};}
}

std::string json_string(std::string_view s) {
    std::string out="\"";
    for (const char c:s) {
        if (c=='"' || c=='\\') {out+='\\';out+=c;}
        else if (static_cast<unsigned char>(c)<32) {char t[8];snprintf(t,sizeof t,"\\u%04x",c);out+=t;}
        else out+=c;
    }
    return out+'"';
}
Eye to_world(const View &v) {
    motion::View scale;
    scale.across=v.across;scale.up=v.up;scale.along=v.along;
    scale.lift=v.lift;scale.widen=v.widen;
    const auto pose=motion::to_world(v.sample,{},scale);
    const auto turn=[&](Vec3 p) {return v.right*p.x+v.above*p.y+v.ahead*p.z;};
    return {v.origin+turn(pose.position),turn(rotate(pose.rotation,{1,0,0})),turn(rotate(pose.rotation,{0,1,0})),
            turn(rotate(pose.rotation,{0,0,1})),pose.fov};
}

math::Pose to_metres(const Eye &e) {
    rig::Affine axes;
    const auto column=[&](int c,Vec3 v) {axes.m[c]=v.y;axes.m[4+c]=v.z;axes.m[8+c]=v.x;};
    column(0,e.right);column(1,e.up);column(2,e.forward);
    return {{e.position.y*.01f,e.position.z*.01f,e.position.x*.01f},rig::rotation(axes),e.fov};
}

Director::Director(std::filesystem::path base,std::unique_ptr<Soundtrack> player,int (*key)(std::string_view),std::function<void(const std::string &)> l):
    folder(std::move(base)),keyOf(key),log(l),people(worker,folder/"mira-rigs",std::move(l)),music(std::move(player)) {}
Director::~Director() {worker.close();} // its jobs write to members
std::filesystem::path Director::performances() const {
    return folder/std::filesystem::path(std::u8string(active.folder.begin(),active.folder.end()));
}

void Director::reload() {
    auto next=read_settings(folder,active,keyOf);
    if (!next.valid) log("Stage: mira-stage.ini is not understood, the previous settings stay");
    active=next;
    // A tool may have switched the stage on without a file.
    if (next.present) switchedOn=next.enabled;
    if (!on()) {if (show) finish("switched off");}
    else scan();
    music->volume(active.volume);
}
// Reads the folder in the background. The indices keep their meaning until the new list replaces the old one.
void Director::scan() {
    scanned=true;
    worker.post([this,root=performances()] {
        std::vector<std::string> problems;
        auto found=motion::read_library(root,problems);
        std::lock_guard lock(guard);
        notes.push_back("Stage: "+std::to_string(found.size())+" performances");
        for (auto &p:problems) notes.push_back("Stage: left out "+p);
        sets=std::move(found);
        ++generation;
    });
}

void Director::problem(std::string text) {
    log("Stage: "+text);
    std::lock_guard lock(guard);
    state.phase=Status::Idle;
    state.problem=std::move(text);
}
void Director::publish() {
    const bool list=++published%15==0;
    auto everyone=list?people.actors(true):std::vector<Cast::Actor>{};
    std::lock_guard lock(guard);
    if (show) {
        state.phase=paused?Status::Paused:Status::Playing;
        state.time=clock.time;
        state.length=clock.length;
        state.loop=clock.loop;
        state.dancers=uint32_t(dancers.size());
    } else if (waiting) state.phase=Status::Waiting;
    state.totals=people.totals;
    viewed=shown;
    if (list) seen=std::move(everyone);
}

void Director::finish(const char *why) {
    if (!show) return;
    show.reset();
    music->stop();
    clock={};
    for (const auto &d:dancers) people.release(d.actor);
    dancers.clear();
    people.watch(0);
    shown={};
    ending=false;
    log(std::string("Stage: ended, ")+why);
    std::lock_guard lock(guard);
    state.phase=waiting?Status::Waiting:Status::Idle;
    state.dancers=0;
    viewed={};
}
void Director::end(const char *why,float seconds) {
    if (ending || !show) return;
    ending=true;
    fade=seconds;
    ended=why;
}

// The world place of the stage. It stays level, wherever the character stands.
void Director::place(const Cast::Actor &lead) {
    const auto rig=people.shape(lead.id);
    if (!rig || !lead.placed || placed) return;
    const auto turn=[&](Vec3 v) {return row(lead.world,0)*v.x+row(lead.world,1)*v.y+row(lead.world,2)*v.z;};
    auto ahead=turn(rig->front());
    ahead.z=0;
    placed=true;
    startedAt=row(lead.world,3);
    shown.origin=startedAt;
    shown.above={0,0,1};
    shown.ahead=unit(ahead);
    shown.right=cross(shown.above,shown.ahead); // left-handed
    shown.placed=true;
}
bool Director::take(uint32_t actor,size_t part,std::string &why) {
    if (!people.engage(actor,show->skeleton,why)) return false;
    dancers.push_back({actor,part});
    return true;
}
// Fills the parts with who is on screen. Runs again when somebody leaves, so a performance goes on after the player
// switches characters.
void Director::recast() {
    // A camera alone needs somebody to stand around, who keeps the game's pose.
    const bool alone=show->dancers.empty();
    const auto list=people.actors();
    const auto fresh=[&](const Cast::Actor &a) {return a.absent<=2;};
    const auto dancing=[&](uint32_t id) {return std::any_of(dancers.begin(),dancers.end(),[&](const Dancer &d) {return d.actor==id;});};
    std::string why;
    if (dancers.empty()) {
        const Cast::Actor *lead{};
        if (chosen) for (const auto &a:list) if (a.id==chosen && fresh(a)) lead=&a;
        // The same character at another distance is another mesh with the same skeleton.
        if (!lead && leading) for (const auto &a:list) if (fresh(a) && a.detail && rig::alike(*leading,*people.shape(a.id))) {lead=&a;break;}
        // Otherwise the player has switched characters, or the view only turned away for a moment. Passers-by stay out.
        if (!lead && (!leading || searching>handOver)) for (const auto &a:list) if (fresh(a) && a.detail*5>=leadDetail*2) {lead=&a;break;}
        if (!lead) return;
        if (alone) people.watch(lead->id);
        else if (!take(lead->id,0,why)) {
            if (why!=trouble) log("Stage: "+why);
            trouble=why;
            return;
        }
        chosen=lead->id;
        const auto shape=people.shape(lead->id);
        // Somebody else stands somewhere else.
        if (leading && !rig::alike(*leading,*shape)) placed=false;
        leading=shape;
        leadDetail=lead->detail;
        shown.across=shown.up=shown.along=shape->bones[size_t(shape->find(rig::role::head))].joint.z/headUnits;
        // The stage has the measure of the steps, the picture that of the height.
        if (const auto *d=people.dancer(lead->id)) shown.across=d->unit();
        place(*lead);
    }
    if (alone) return;
    const bool shared=show->dancers.size()==1 && active.squad;
    const size_t parts=shared?motion::maxDancers:std::min(show->dancers.size(),motion::maxDancers);
    if (dancers.size()>=parts) return;
    uint32_t detail{};
    for (const auto &a:list) if (a.id==dancers[0].actor) detail=a.detail;
    for (const auto &a:list) {
        if (dancers.size()>=parts) break;
        // The company is drawn as carefully as the lead. Passers-by are not.
        if (!fresh(a) || dancing(a.id) || a.detail*5<detail*2) continue;
        size_t part=0;
        if (!shared) while (std::any_of(dancers.begin(),dancers.end(),[&](const Dancer &d) {return d.part==part;})) ++part;
        take(a.id,part,why);
    }
}
bool Director::begin() {
    const auto next=waiting;
    if (show) finish("replaced");
    show=next;
    placed=false;
    shown={};
    leading.reset();
    leadDetail=0;
    chosen=picked;
    trouble.clear();
    recast();
    if (dancers.empty() && !show->dancers.empty()) {
        show.reset();
        return false;
    }
    waiting.reset();
    poses.resize(show->dancers.size());
    clock.start(show->length,active.loop || show->set.loop);
    musicAsked=held=paused=ending=deaf=false;
    musicWait=running=searching=0;
    weight=0;
    fade=active.fade;
    jumped=true;
    log("Stage: playing "+show->set.id+" with "+std::to_string(dancers.size())+" dancers"+(show->note.empty()?"":", "+show->note));
    std::lock_guard lock(guard);
    state.current=waitingIndex;
    state.problem.clear();
    return true;
}

// Takes the soundtrack to where the clock was put.
void Director::cue() {
    if (!musicAsked) return;
    const double at=clock.time+show->set.audioOffset;
    musicWait=0;
    if (at>=0) return music->seek(at);
    music->stop();
    musicAsked=false;
}
// The motion time the listener hears, or NaN. Opens the soundtrack once its first sample is due.
double Director::listen(double &seconds) {
    constexpr double silent=std::numeric_limits<double>::quiet_NaN();
    const auto &set=show->set;
    if (!active.music || set.music.empty() || ending) return silent;
    if (!musicAsked) {
        const double at=clock.time+set.audioOffset;
        if (at<0) return silent;
        music->play(set.music,at,active.volume*set.volume);
        musicAsked=true;
        musicWait=0;
    }
    const auto r=music->now();
    if (r.heard) return r.time-set.audioOffset;
    if (!r.error.empty() && !deaf) {
        deaf=true;
        log("Stage: no music, "+r.error);
    }
    // Dancing ahead of a soundtrack that is still opening would only make the clock stand still later.
    if (r.error.empty() && !r.over && (musicWait+=seconds)<musicPatience) seconds=0;
    return silent;
}

void Director::advance(double seconds) {
    seconds=std::clamp(seconds,0.,.25);
    running+=seconds;
    std::erase_if(dancers,[&](const Dancer &d) {
        if (people.dancer(d.actor) && people.seen(d.actor,3)) return false;
        people.release(d.actor);
        return true;
    });
    if (show->dancers.empty()) {
        if (!placed) recast();
    } else {
        if (dancers.empty() || published%30==0) recast();
        if (dancers.empty()) {
            if ((searching+=seconds)>losePatience) return finish("nobody left to dance");
        } else searching=0;
    }
    if (Cast::Actor a;!dancers.empty() && dancers[0].part==0 && people.where(dancers[0].actor,a)) {
        if (!placed) place(a);
        else if (active.stopOnMove && math::distance(row(a.world,3),startedAt)>walked) end("the character moved",active.fade);
    }
    if (paused!=held) {held=paused;music->pause(held);}
    const float step=float(seconds);
    if (ending) weight=fade>0?weight-step/fade:0;
    else if (weight<1) weight=fade>0?std::min(1.f,weight+step/fade):1;
    if (ending && weight<=0) return finish(ended.c_str());
    if (!paused && !ending) {
        double dt=seconds;
        const double heard=listen(dt);
        if (clock.advance(dt,heard)) {
            cue();
            jumped=true;
        }
        if (clock.finished) end("finished",active.fade);
    }
    const double at=clock.time*motion::frameRate;
    shown.playing=show->camera && active.camera && !ending;
    shown.time=clock.time;
    shown.length=clock.length;
    shown.lift=active.cameraHeight*100;
    shown.widen=active.cameraFov;
    if (show->camera) shown.sample=motion::sample(*show->camera,at);
    for (size_t i=0;i<poses.size();++i) show->dancers[i].solver->evaluate(at,poses[i]);
    for (auto &d:dancers) {
        auto *who=people.dancer(d.actor);
        if (!who) continue;
        // The parts of one work are choreographed around the place of the first dancer.
        if (Cast::Actor a;d.part && !d.formed && placed && people.where(d.actor,a)) {
            const auto &rig=who->shape();
            const auto x=row(a.world,0),y=row(a.world,1),z=row(a.world,2),offset=shown.origin-row(a.world,3);
            const float size=1/std::max(dot(x,x),1e-6f);
            const Vec3 local{dot(offset,x)*size,dot(offset,y)*size,dot(offset,z)*size},ahead{dot(shown.ahead,x),dot(shown.ahead,y),dot(shown.ahead,z)};
            d.stage.position={dot(local,rig.side())*.01f,local.z*.01f,dot(local,rig.front())*.01f};
            d.stage.rotation=math::axis_angle({0,1,0},std::atan2(dot(ahead,rig.side()),dot(ahead,rig.front()))*180/math::pi);
            d.formed=true;
        }
        who->step(poses[d.part],d.stage,smooth(weight),active.cloth,active.legs,step,jumped);
    }
    jumped=false;
}

void Director::obey() {
    Order now;
    std::vector<std::string> lines;
    {
        std::lock_guard lock(guard);
        std::swap(now,order);
        lines.swap(notes);
    }
    for (const auto &line:lines) log(line);
    for (const auto &[name,value]:now.options) {
        set_option(active,name,value);
        if (name=="volume") music->volume(active.volume*(show?show->set.volume:1));
        if (name=="loop" && show) clock.loop=active.loop;
        if (name=="music" && !active.music) {music->stop();musicAsked=false;}
    }
    if (now.lead) {
        if (*now.lead==~0u) {
            const auto list=people.actors();
            size_t at=0;
            for (size_t i=0;i<list.size();++i) if (list[i].id==chosen) at=i+1;
            chosen=list.empty()?0:list[at%list.size()].id;
        } else chosen=*now.lead;
        picked=chosen;
        // Everyone gives up their part, the next cast starts with the chosen one.
        leading.reset();
        leadDetail=0;
        if (show && !(dancers.size() && dancers[0].actor==chosen)) {
            for (const auto &d:dancers) people.release(d.actor);
            dancers.clear();
            placed=false;
        }
    }
    if (now.start) {waiting=std::move(now.start);waitingIndex=now.index;waited=0;}
    if (now.stop) {waiting.reset();end("stopped",active.fade);}
    if (now.pause) paused=*now.pause;
    if (now.loop) {active.loop=*now.loop;clock.loop=*now.loop;}
    if (now.seek && show) {
        clock.seek(*now.seek);
        cue();
        jumped=true;
    }
}
void Director::shortcuts(bool focused) {
    unsigned now{};
    if (focused) for (unsigned k=0;k<KeyCount;++k) if (active.keys[k] && (GetAsyncKeyState(active.keys[k])&0x8000)) now|=1u<<k;
    const unsigned pressed=now&~keys;
    keys=now;
    if (!pressed) return;
    int32_t current,count;
    {
        std::lock_guard lock(guard);
        current=std::max(state.current,0);
        count=int32_t(sets.size());
    }
    if (pressed&1u<<Pause) pause(!paused);
    if (pressed&1u<<Lead) lead(~0u);
    if (!count) return;
    if (pressed&1u<<Toggle) {
        if ((show && !ending) || waiting) stop();
        else play(uint32_t(std::min(current,count-1)));
    } else if (pressed&(1u<<Next|1u<<Previous)) play(uint32_t((current+(pressed&1u<<Next?1:count-1))%count));
}
void Director::tick(double seconds,bool focused) {
    if (!on()) {
        if (show) finish("switched off");
        return;
    }
    shortcuts(focused);
    obey();
    people.frame();
    if (watched>=0 && (watched+=seconds)>60) {
        watched=-1;
        if (!people.totals.tables) log("Stage: no bone tables in a minute. The game fills them in a way this module does not see");
        else if (!people.totals.draws) log("Stage: bone tables are filled, but no draw with known vertices reads them");
    }
    if (waiting) {
        waited+=seconds;
        if (!begin() && waited>castPatience) {
            waiting.reset();
            problem(trouble.empty()?"no character whose skeleton is known":trouble);
        }
    }
    if (show) advance(seconds);
    publish();
}

std::optional<float> Director::morph(size_t part,const std::string &name) const {
    if (!show || part>=show->dancers.size()) return {};
    const auto &tracks=show->dancers[part].expression().morphs;
    const auto it=tracks.find(name);
    if (it==tracks.end()) return {};
    return motion::sample(it->second,clock.time*motion::frameRate);
}
float Director::presence() const {return show?smooth(weight):0;}
std::optional<size_t> Director::part(uint32_t actor) const {
    for (const auto &d:dancers) if (d.actor==actor) return d.part;
    return {};
}

std::vector<Listed> Director::library(uint32_t &g) const {
    std::lock_guard lock(guard);
    g=generation;
    std::vector<Listed> out;
    for (const auto &s:sets) out.push_back({s.id,s.name,uint32_t(s.motions.size()),!s.camera.empty(),!s.music.empty()});
    return out;
}
Status Director::status() const {std::lock_guard lock(guard);return state;}
View Director::view() const {std::lock_guard lock(guard);return viewed;}
std::vector<Cast::Actor> Director::crowd() const {std::lock_guard lock(guard);return seen;}

bool Director::play(uint32_t index) {
    motion::Set set;
    const auto mine=++ticket;
    {
        std::lock_guard lock(guard);
        if (index>=sets.size()) return false;
        set=sets[index];
        order.start.reset();
        order.stop=false;
        order.pause=false;
        state.phase=Status::Loading;
        state.current=int32_t(index);
        state.problem.clear();
    }
    switchedOn=true;
    worker.post([this,mine,index,set=std::move(set)] {
        std::shared_ptr<const motion::Performance> loaded;
        std::string why;
        try {loaded=motion::load_performance(set);} catch (const std::exception &e) {why=e.what();}
        std::lock_guard lock(guard);
        if (ticket!=mine) return;
        if (!loaded) {
            state.phase=Status::Idle;
            state.problem=why;
            notes.push_back("Stage: "+why);
            return;
        }
        order.start=std::move(loaded);
        order.index=int32_t(index);
    });
    return true;
}
bool Director::play(std::string_view id) {
    uint32_t index{};
    {
        std::lock_guard lock(guard);
        const auto it=std::find_if(sets.begin(),sets.end(),[&](const auto &s) {return s.id==id;});
        if (it==sets.end()) return false;
        index=uint32_t(it-sets.begin());
    }
    return play(index);
}
void Director::stop() {
    ++ticket;
    std::lock_guard lock(guard);
    order.start.reset();
    order.stop=true;
    if (state.phase==Status::Loading) state.phase=Status::Idle;
}
void Director::pause(bool on) {std::lock_guard lock(guard);order.pause=on;}
void Director::seek(double seconds) {std::lock_guard lock(guard);order.seek=seconds;}
void Director::loop(bool on) {std::lock_guard lock(guard);order.loop=on;}
void Director::lead(uint32_t actor) {std::lock_guard lock(guard);order.lead=actor;}
bool Director::option(std::string_view name,std::string_view value) {
    Settings trial;
    if (!set_option(trial,name,value)) return false;
    std::lock_guard lock(guard);
    order.options.emplace_back(name,value);
    return true;
}

Reply Director::command(std::span<const std::string> words) {
    const auto wrong=[](const char *what) {return Reply{{},what};};
    const auto is=[&](const char *name,size_t arguments) {return words.size()==arguments+1 && words[0]==name;};
    if (words.empty() || is("status",0)) {
        // Without a settings file nothing was read yet. The next request sees the result.
        if (!scanned) scan();
        uint32_t g{};
        const auto list=library(g);
        const auto s=status();
        constexpr const char *phases[]={"idle","loading","waiting","playing","paused"};
        std::string out="\"enabled\":"+std::string(on()?"true":"false")+",\"library\":"+std::to_string(g)+",\"phase\":\""+phases[s.phase]+"\",\"current\":"+
            std::to_string(s.current)+",\"time\":"+number(s.time)+",\"length\":"+number(s.length)+",\"loop\":"+(s.loop?"true":"false")+",\"dancing\":"+
            std::to_string(s.dancers)+",\"tables\":"+std::to_string(s.totals.tables)+",\"draws\":"+std::to_string(s.totals.draws)+",\"swaps\":"+std::to_string(s.totals.swaps)+
            ",\"meshes\":"+std::to_string(s.totals.meshes)+",\"rigs\":"+std::to_string(s.totals.rigs)+",\"refused\":"+std::to_string(s.totals.refused)+
            ",\"problem\":"+(s.problem.empty()?"null":json_string(s.problem));
        if (words.empty()) {
            out+=",\"sets\":[";
            for (size_t i=0;i<list.size();++i) out+=(i?",":"")+("{\"index\":"+std::to_string(i))+",\"id\":"+json_string(list[i].id)+",\"name\":"+json_string(list[i].name)+
                ",\"dancers\":"+std::to_string(list[i].dancers)+",\"camera\":"+(list[i].camera?"true":"false")+",\"music\":"+(list[i].music?"true":"false")+"}";
            out+="]";
        }
        return {out};
    }
    if (is("cast",0)) {
        std::string out="\"actors\":[";
        bool first=true;
        for (const auto &a:crowd()) {
            char key[20];
            snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(a.rig));
            out+=(first?"":",")+("{\"actor\":"+std::to_string(a.id))+",\"rig\":"+(a.rig?json_string(key):"null")+",\"indices\":"+std::to_string(a.detail)+",\"confidence\":"+
                number(a.confidence)+",\"dancing\":"+(a.dancing?"true":"false")+",\"state\":"+json_string(a.state)+"}";
            first=false;
        }
        return {out+"]"};
    }
    if (is("play",2)) {
        // The number of the list the index was taken from comes first, so a list that changed since is noticed.
        uint32_t asked{},index{},g{};
        if (!parse(words[1],asked) || !parse(words[2],index)) return wrong("malformed");
        library(g);
        if (asked!=g) return wrong("stale");
        return play(index)?Reply{}:wrong("not_found");
    }
    if (is("stop",0)) {stop();return {};}
    if (is("pause",0)) {pause(true);return {};}
    if (is("resume",0)) {pause(false);return {};}
    if (is("seek",1)) {
        double v{};
        if (!parse(words[1],v) || !std::isfinite(v)) return wrong("malformed");
        seek(v);
        return {};
    }
    if (is("loop",1)) {
        if (words[1]!="on" && words[1]!="off") return wrong("malformed");
        loop(words[1]=="on");
        return {};
    }
    if (is("lead",1)) {
        uint32_t v{};
        if (words[1]=="next") v=~0u;
        else if (words[1]!="auto" && !parse(words[1],v)) return wrong("malformed");
        lead(v);
        return {};
    }
    if (is("option",2)) return option(words[1],words[2])?Reply{}:wrong("range");
    if (is("on",0)) {
        if (!scanned) scan();
        switchedOn=true;
        return {};
    }
    if (is("off",0)) {switchedOn=false;return {};}
    return wrong("malformed");
}
}
