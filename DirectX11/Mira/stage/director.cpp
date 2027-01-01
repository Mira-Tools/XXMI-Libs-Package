#include "director.h"
#include "company.h"
#include "../Keys.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace mira::stage {
namespace {
// The height of the head joint of the model most motions are made on, in MMD units. Camera work is measured against it.
constexpr float headUnits=15.255f;
constexpr double musicPatience=3;   // seconds the clock waits for a soundtrack that is being opened
constexpr double castPatience=60;   // seconds a request waits for a character that can dance
constexpr double losePatience=4;    // seconds a performance goes on with nobody on screen
constexpr double handOver=1;        // seconds before somebody else takes over
constexpr float ownPlace=50;        // centimetres from where the game has the player's character. Doubles stand further off
constexpr float walked=30;          // centimetres the character may move before the dance ends
constexpr float placeSpeed=1,placeLift=.3f,placeTurn=90; // metres and degrees per second of a held key
constexpr float farthest=5;         // metres from where the game has the character, whose bounds and light stay there
constexpr double saveDelay=1;       // seconds that places rest before they are saved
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
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
// Where a character stands. Its own space is the one of the motion library: metres, X right, Y up, Z ahead.
struct Footing {
    Vec3 at{},right{},up{},ahead{};
    float size=1;
    Footing(const Cast::Actor &a,const rig::Rig &rig):at(row(a.world,3)) {
        const auto turn=[&](Vec3 v) {return row(a.world,0)*v.x+row(a.world,1)*v.y+row(a.world,2)*v.z;};
        right=unit(turn(rig.side()));
        up=unit(turn({0,0,1}));
        ahead=unit(turn(rig.front()));
        size=std::max(std::sqrt(dot(row(a.world,0),row(a.world,0))),1e-3f);
    }
    Vec3 way(Vec3 world) const {return {dot(world,right),dot(world,up),dot(world,ahead)};}
    Vec3 inside(Vec3 world) const {return way(world-at)*(.01f/size);}
};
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
    folder(std::move(base)),keyOf(key),log(l),people(worker,folder/"mira-rigs",std::move(l)),music(std::move(player)) {
    music->home(folder);
}
Director::~Director() {worker.close();} // its jobs write to members
std::filesystem::path Director::performances() const {
    return folder/std::filesystem::path(std::u8string(active.folder.begin(),active.folder.end()));
}

void Director::reload() {
    auto next=read_settings(folder,active,keyOf);
    if (!next.valid) log("Stage: mira-stage.ini is not understood, the previous settings stay");
    const auto was=std::exchange(active,next);
    if (next.present) {
        std::lock_guard lock(guard);
        // What was not saved yet counts for more than the file.
        if (placesSaved) places=next.places;
        ++placeRevision;
    }
    // A tool may have switched the stage on without a file.
    if (next.present) switchedOn=next.enabled;
    if (!switchedOn) {if (show) finish("switched off");}
    else scan();
    adopt(was);
}
// What counts at once while a performance plays.
void Director::adopt(const Settings &was) {
    {
        std::lock_guard lock(guard);
        told=active;
    }
    music->volume(active.volume*(show?show->set.volume:1));
    music->speed(active.speed);
    if (!show) return;
    if (active.loop!=was.loop) clock.loop=active.loop || show->set.loop;
    if (active.audioOffset!=was.audioOffset) cue();
    if (!active.music && was.music) {
        music->stop();
        musicAsked=false;
    }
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
    company().dancing=show && !dancers.empty();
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

void Director::finish(const char *why,bool next) {
    if (!show) return;
    show.reset();
    formation.reset();
    music->stop();
    if (!next) music->release();
    clock={};
    for (const auto &d:dancers) people.release(d.actor);
    dancers.clear();
    company().dancing=false;
    gone.clear();
    grips.clear();
    grab={};
    people.watch(0);
    shown=floor={};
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
void Director::stand(const Cast::Actor &lead) {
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
    floor=shown;
}
int Director::free_number() const {
    int n=1;
    while (std::any_of(dancers.begin(),dancers.end(),[&](const Dancer &d) {return d.number==n;})) ++n;
    return std::min(n,int(motion::maxCast));
}
Director::Dancer *Director::by_number(int number) {
    for (auto &d:dancers) if (d.number==number) return &d;
    return nullptr;
}
bool Director::take(uint32_t actor,size_t part,std::string &why) {
    if (!people.engage(actor,show->skeleton,why)) return false;
    Dancer d;
    d.actor=actor;
    d.part=part;
    d.number=free_number();
    const auto &body=people.dancer(actor)->bones();
    d.arms=motion::Arms(body);
    d.twists=motion::Twists(body);
    d.entered=active.fade>0?0.f:1.f;
    const auto shape=people.shape(actor);
    if (const auto it=std::find_if(gone.begin(),gone.end(),[&](const Gone &g) {return shape && rig::alike(*g.shape,*shape);});it!=gone.end()) {
        d.entered=it->entered;
        gone.erase(it);
    }
    dancers.push_back(std::move(d));
    recount=true;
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
        // Doubles look like the player's character, which leads. Where that one stands is known from the game.
        if (float at[3];!lead && company().leader(at)) {
            float least=ownPlace;
            for (const auto &a:list) if (fresh(a) && a.placed) if (const float away=std::hypot(a.world[12]-at[0],a.world[13]-at[1],a.world[14]-at[2]);away<least) {
                least=away;
                lead=&a;
            }
            // The places of everybody take some frames to come.
            if (!lead && (waiting?waited:searching)<handOver) return;
        }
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
        pace=shown.up=shown.along=shape->bones[size_t(shape->find(rig::role::head))].joint.z/headUnits;
        // The stage has the measure of the steps, the picture that of the height.
        if (const auto *d=people.dancer(lead->id)) pace=d->unit();
        stand(*lead);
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
    // Who dances on goes from the last pose to the first one.
    struct Last {uint32_t actor;float entered;std::vector<motion::Transform> pose;};
    std::vector<Last> last;
    const float before=show?weight:0;
    if (show) {
        if (active.blend>0) for (const auto &d:dancers) if (auto *who=people.dancer(d.actor)) last.push_back({d.actor,d.entered,who->pose()});
        finish("replaced",true);
    }
    show=next;
    formation=waitingPlaces;
    placed=false;
    shown=floor={};
    pace=shown.across;
    center={};
    leading.reset();
    leadDetail=0;
    chosen=picked;
    trouble.clear();
    recast();
    if (dancers.empty() && !show->dancers.empty()) {
        show.reset();
        music->release();
        return false;
    }
    waiting.reset();
    waitingPlaces.reset();
    poses.resize(show->dancers.size());
    singing=std::any_of(show->dancers.begin(),show->dancers.end(),[](const auto &d) {
        const auto &tracks=d.expression().morphs;
        return std::any_of(tracks.begin(),tracks.end(),[](const auto &t) {return std::any_of(t.second.keys.begin(),t.second.keys.end(),[](const auto &k) {return std::abs(k.weight)>1e-3f;});});
    });
    clock.start(show->length,active.loop || show->set.loop);
    musicAsked=held=paused=ending=deaf=sounding=false;
    musicWait=running=searching=0;
    weight=0;
    fade=active.fade;
    jumped=true;
    for (auto &d:dancers) for (auto &l:last) if (l.actor==d.actor) {
        weight=before;
        d.entered=l.entered;
        people.dancer(d.actor)->ease(std::move(l.pose),active.blend);
    }
    music->speed(active.speed);
    log("Stage: playing "+show->set.id+" with "+std::to_string(dancers.size())+" dancers"+(show->note.empty()?"":", "+show->note));
    std::lock_guard lock(guard);
    state.current=waitingIndex;
    state.problem.clear();
    return true;
}

// Takes the soundtrack to where the clock was put.
void Director::cue() {
    if (!musicAsked) return;
    const double at=clock.time+offset();
    musicWait=0;
    if (at>=0) return music->seek(at);
    music->stop();
    musicAsked=false;
}
// The motion time the listener hears, or NaN. Opens the soundtrack once its first sample is due.
double Director::listen(double &seconds) {
    constexpr double silent=std::numeric_limits<double>::quiet_NaN();
    const auto &set=show->set;
    const bool was=std::exchange(sounding,false);
    if (!active.music || set.music.empty() || ending) return silent;
    if (!musicAsked) {
        const double at=clock.time+offset();
        if (at<0) return silent;
        music->play(set.music,at,active.volume*set.volume);
        musicAsked=true;
        musicWait=0;
    }
    const auto r=music->now();
    // A jump or a start over opens the file again, which must not let the game back in for a moment.
    sounding=r.heard || (was && r.error.empty() && !r.over);
    if (r.heard) return r.time-offset();
    if (!r.error.empty() && !deaf) {
        deaf=true;
        log("Stage: no music, "+r.error);
    }
    // Dancing ahead of a soundtrack that is still opening would only make the clock stand still later.
    if (r.error.empty() && !r.over && (musicWait+=seconds)<musicPatience) seconds=0;
    return silent;
}

// The game's own sound steps back for as long as ours is heard.
void Director::hush() {
    const bool ours=sounding && !paused && !ending && active.volume*show->set.volume>0;
    music->duck(ours?active.gameVolume:1);
    if (const auto text=music->complaint();!text.empty()) log("Stage: "+text);
}

// The clock is somewhere else now. Everybody goes there instead of being there, but the camera cuts.
void Director::ease() {
    if (!(active.blend>0)) {
        jumped=true;
        return;
    }
    for (const auto &d:dancers) if (auto *who=people.dancer(d.actor)) who->ease(who->pose(),active.blend);
}

void Director::advance(double seconds) {
    seconds=std::clamp(seconds,0.,.25);
    running+=seconds;
    std::erase_if(dancers,[&](const Dancer &d) {
        if (people.dancer(d.actor) && people.seen(d.actor,3)) return false;
        if (auto shape=people.shape(d.actor)) gone.push_back({std::move(shape),d.entered,running});
        people.release(d.actor);
        recount=true;
        return true;
    });
    std::erase_if(gone,[&](const Gone &g) {return g.when+losePatience<running;});
    if (show->dancers.empty()) {
        if (!placed) recast();
    } else {
        if (dancers.empty() || published%30==0) recast();
        if (dancers.empty()) {
            if ((searching+=seconds)>losePatience) return finish("nobody left to dance");
        } else searching=0;
    }
    if (Cast::Actor a;!dancers.empty() && dancers[0].part==0 && people.where(dancers[0].actor,a)) {
        if (!placed) stand(a);
        else if (active.stopOnMove && math::distance(row(a.world,3),startedAt)>walked) end("the character moved",active.fade);
    }
    if (paused!=held) {held=paused;music->pause(held);}
    const float step=float(seconds);
    if (ending) weight=fade>0?weight-step/fade:0;
    else if (weight<1) weight=fade>0?std::min(1.f,weight+step/fade):1;
    if (ending && weight<=0) return finish(ended.c_str());
    for (auto &d:dancers) if (d.entered<1) d.entered=active.fade>0?std::min(1.f,d.entered+step/active.fade):1;
    if (!paused && !ending) {
        double dt=seconds;
        const double heard=listen(dt);
        if (clock.advance(dt,heard,active.speed)) {
            cue();
            ease();
        }
        if (clock.finished) end("finished",active.fade);
    }
    hush();
    const double at=clock.time*motion::frameRate;
    shown.playing=show->camera && active.camera && !ending;
    shown.across=pace*(dancers.empty()?1:active.stride);
    shown.time=clock.time;
    shown.length=clock.length;
    shown.lift=active.cameraHeight*100;
    shown.widen=active.cameraFov;
    if (show->camera) shown.sample=motion::sample(*show->camera,at);
    for (size_t i=0;i<poses.size();++i) show->dancers[i].solver->evaluate(at,poses[i]);
    arrange(step);
    for (auto &d:dancers) if (auto *who=people.dancer(d.actor))
        who->step(poses[d.part],d.stage,smooth(std::min(weight,d.entered)),active.cloth,active.legs,step,jumped,active.stride);
    // Everybody stands before the first hand reaches for somebody.
    hold();
    give_way(paused?0:step);
    jumped=false;
}

// Where everyone dances in this frame.
void Director::arrange(float seconds) {
    const auto goal=motion::moved(motion::Place{},spots[0]);
    motion::approach(center,goal,seconds);
    if (placed) {
        const auto world=[&](Vec3 v) {return floor.right*v.x+floor.above*v.y+floor.ahead*v.z;};
        shown.origin=floor.origin+world(center.position)*100;
        shown.ahead=world(rotate(center.rotation,{0,0,1}));
        shown.right=world(rotate(center.rotation,{1,0,0}));
    }
    for (auto &d:dancers) {
        auto *who=people.dancer(d.actor);
        if (!who) continue;
        // The parts of one work are choreographed around the place of the first dancer. Who shares a solo dances where
        // it stands.
        if (Cast::Actor a;d.number>1 && !d.formed && placed && people.where(d.actor,a)) {
            const Footing foot(a,who->shape());
            const auto ahead=foot.way(floor.ahead);
            d.own.position=foot.inside(floor.origin);
            d.own.rotation=math::axis_angle({0,1,0},std::atan2(ahead.x,ahead.z)*180/math::pi);
            if (!d.part) d.base={rotate(inverse(d.own.rotation),d.own.position)*-1,inverse(d.own.rotation)};
            d.formed=true;
            d.settled=false;
        }
        auto to=motion::moved(d.base,{},goal,spots[size_t(d.number)]);
        const auto way=to.position-d.base.position;
        if (const float away=std::sqrt(dot(way,way));away>farthest) to.position=d.base.position+way*(farthest/away);
        if (d.settled) motion::approach(d.now,to,seconds);
        else d.now=to;
        d.settled=true;
        d.stage={d.own.position+rotate(d.own.rotation,d.now.position),math::normalize(d.own.rotation*d.now.rotation)};
        if (formation && !formation->empty() && active.spacing!=1)
            d.stage.position=d.stage.position+rotate(d.stage.rotation,motion::to_game(formation->at(d.part,clock.time))*((active.spacing-1)*active.stride*who->unit()*.01f));
    }
}

// The contacts of the performance that these dancers can keep.
void Director::take_contacts() {
    recount=false;
    grips.clear();
    const auto &all=show->set.contacts;
    std::string missing;
    for (const auto &c:all) {
        const auto *hand=by_number(c.dancer),*goal=c.other?by_number(c.other):hand;
        std::string why;
        Grip grip{&c};
        if (!hand || !goal) why="nobody dances this part";
        else if (!hand->arms.has(c.left)) why="no such hand";
        else if (c.other && c.other!=c.dancer && show->dancers.size()<2) why="everybody dances alone";
        else if (!c.stage) {
            const auto wanted=motion::plain(c.bone);
            const auto &body=people.dancer(goal->actor)->bones();
            for (size_t i=0;i<body.size() && grip.bone<0;++i) if (motion::plain(body[i].name)==wanted) grip.bone=int(i);
            if (grip.bone<0) why="no bone "+c.bone;
        }
        if (why.empty()) grips.push_back(grip);
        else missing+=", "+c.name+" left out: "+why;
    }
    if (!all.empty()) log("Stage: "+std::to_string(grips.size())+" of "+std::to_string(all.size())+" contacts"+missing);
}
void Director::hold() {
    if (recount) take_contacts();
    if (grips.empty()) return;
    struct Aim {Dancer *hand;bool left;motion::Goal goal;};
    std::vector<Aim> aims;
    for (const auto &g:grips) {
        const auto &c=*g.contact;
        auto *hand=by_number(c.dancer),*goal=c.other?by_number(c.other):hand;
        const float much=c.strength(clock.time)*smooth(weight);
        if (!hand || !goal || !(much>0)) continue;
        // Two can only meet once it is known how they stand.
        if (goal!=hand && ((hand->number>1 && !hand->formed) || (goal->number>1 && !goal->formed))) continue;
        // In the space of the performance, which every dancer knows its own way to.
        motion::Transform anchor{};
        if (g.bone>=0) {
            const auto &figure=people.dancer(goal->actor)->figure();
            const auto back=inverse(goal->stage.rotation);
            anchor.position=rotate(back,figure.position[size_t(g.bone)]-goal->stage.position);
            anchor.rotation=math::normalize(back*figure.rotation[size_t(g.bone)]);
        }
        anchor.position=anchor.position+rotate(anchor.rotation,c.offset);
        const auto &into=hand->stage;
        aims.push_back({hand,c.left,{into.position+rotate(into.rotation,anchor.position),math::normalize(into.rotation*anchor.rotation*c.turn),much,c.turns}});
    }
    std::vector<motion::Goal> goals;
    for (auto &d:dancers) {
        if (std::none_of(aims.begin(),aims.end(),[&](const Aim &a) {return a.hand==&d;})) continue;
        auto &figure=people.dancer(d.actor)->figure();
        d.twists.note(figure);
        for (const bool left:{true,false}) {
            goals.clear();
            for (const auto &a:aims) if (a.hand==&d && a.left==left) goals.push_back(a.goal);
            if (!goals.empty()) d.arms.reach(figure,left,goals);
        }
        figure.settle();
        d.twists.follow(figure);
        figure.settle();
    }
}

// Takes the part under the cursor when the key goes down, leads it in the plane of the picture and lets it swing back
// in the end.
void Director::drag(bool held,bool pressed) {
    auto *d=grab.number?by_number(grab.number):nullptr;
    if (!held) {
        if (d && d->puppet) d->puppet->release();
        grab={};
        return;
    }
    Sight look;
    if (!show || (!pressed && !d) || !sight || !sight(look)) return;
    const auto stands=[&](const Dancer &who) -> std::optional<Footing> {
        Cast::Actor a;
        const auto *dancer=people.dancer(who.actor);
        if (!dancer || !people.where(who.actor,a)) return {};
        return Footing(a,dancer->shape());
    };
    if (d) {
        const float deep=dot(look.direction,look.ahead);
        const auto foot=stands(*d);
        if (deep<.01f || !foot || !d->puppet) return;
        const auto to=look.origin+look.direction*(dot(grab.at-look.origin,look.ahead)/deep);
        d->puppet->pull(grab.part,foot->way(to-grab.at)*(.01f/foot->size));
        return;
    }
    float nearest=std::numeric_limits<float>::infinity();
    for (auto &who:dancers) {
        const auto foot=stands(who);
        if (!foot) continue;
        auto &dancer=*people.dancer(who.actor);
        if (!who.puppet) who.puppet=std::make_unique<motion::Puppet>(dancer.bones());
        const auto hit=who.puppet->pick(dancer.figure(),{foot->inside(look.origin),foot->way(look.direction)});
        const float away=hit.distance*foot->size*100;
        if (!hit || away>=nearest) continue;
        nearest=away;
        grab={who.number,hit.part,look.origin+look.direction*away};
    }
}
// What the mouse pulls, after everything that the motion asks for.
void Director::give_way(float seconds) {
    for (auto &d:dancers) if (d.puppet && d.puppet->moving()) {
        d.puppet->step(seconds);
        auto &figure=people.dancer(d.actor)->figure();
        d.twists.note(figure);
        d.puppet->apply(figure,smooth(weight));
        figure.settle();
        d.twists.follow(figure);
        figure.settle();
    }
}

bool Director::place(uint32_t who,const motion::Spot &spot) {
    // Half a turn has two signs, so the angle is only checked for its size.
    const auto next=motion::within(spot);
    if (who>=places.size() || next.x!=spot.x || next.y!=spot.y || next.z!=spot.z || !(std::abs(spot.turn)<=360)) return false;
    std::lock_guard lock(guard);
    if (places[who]==next) return true;
    places[who]=next;
    placesSaved=false;
    placesChanged=std::chrono::steady_clock::now();
    ++placeRevision;
    return true;
}
// Held keys move whoever is selected, while there is someone to see.
void Director::shift(unsigned held,unsigned pressed,float seconds) {
    constexpr unsigned all=(1u<<Drag)-(1u<<PlaceNext);
    if (!(held&all) || !show) return;
    if (pressed&1u<<PlaceNext) {
        int next=0;
        for (const auto &d:dancers) if (d.number>selected && (!next || d.number<next)) next=d.number;
        selected=next;
        log("Stage: the place keys move "+(selected?"dancer "+std::to_string(selected):std::string("the stage")));
    }
    auto spot=spots[size_t(selected)];
    const auto way=[&](Key more,Key less) {return float((held>>more)&1)-float((held>>less)&1);};
    if (pressed&1u<<PlaceReset) spot={};
    spot.x+=way(PlaceRight,PlaceLeft)*placeSpeed*seconds;
    spot.y+=way(PlaceUp,PlaceDown)*placeLift*seconds;
    spot.z+=way(PlaceForward,PlaceBack)*placeSpeed*seconds;
    spot.turn+=way(PlaceTurnRight,PlaceTurnLeft)*placeTurn*seconds;
    place(uint32_t(selected),motion::within(spot));
}
// Takes over the places and saves them once they rest.
void Director::keep() {
    const uint32_t revision=placeRevision;
    std::lock_guard lock(guard);
    if (revision!=arranged) {
        spots=places;
        arranged=revision;
    }
    if (placesSaved || std::chrono::steady_clock::now()-placesChanged<std::chrono::duration<double>(saveDelay)) return;
    placesSaved=true;
    worker.post([this,wanted=places] {
        const bool saved=save_places(folder,wanted,keyOf);
        std::lock_guard held(guard);
        notes.push_back(saved?"Stage: places saved":"Stage: the places could not be saved in mira-stage.ini");
    });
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
    if (!now.options.empty()) {
        const auto was=active;
        for (const auto &[name,value]:now.options) set_option(active,name,value);
        adopt(was);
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
    if (now.start) {
        waiting=std::move(now.start);
        waitingPlaces=std::move(now.places);
        waitingIndex=now.index;
        waited=0;
    }
    if (now.stop) {waiting.reset();end("stopped",active.fade);}
    if (now.pause) paused=*now.pause;
    if (now.loop) {
        active.loop=clock.loop=*now.loop;
        std::lock_guard lock(guard);
        told.loop=*now.loop;
    }
    if (now.seek && show) {
        clock.seek(*now.seek);
        cue();
        ease();
    }
}
void Director::shortcuts(bool focused,double seconds) {
    unsigned now{};
    if (focused) for (unsigned k=0;k<KeyCount;++k) if (active.keys[k] && Mira::KeyDown(active.keys[k])) now|=1u<<k;
    const unsigned pressed=now&~keys;
    keys=now;
    shift(now,pressed,float(std::min(seconds,.1)));
    if (active.keys[Drag]) drag(now&1u<<Drag,pressed&1u<<Drag);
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
void Director::tick(double seconds,bool focused,bool looked) {
    if (posing()) {
        people.hold(poseWanted);
        if (!poseWanted && !people.holding()) posed=false;
    }
    if (std::exchange(asleep,!on()) && !asleep) people.wake();
    if (!switchedOn) {
        if (show) finish("switched off");
        // Nobody is studied, as nobody is going to dance.
        if (posing() && looked) people.frame(false);
        return;
    }
    people.survey(company().there());
    shortcuts(focused,seconds);
    obey();
    keep();
    if (looked) people.frame();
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
        std::shared_ptr<const motion::Formation> places;
        std::string why;
        try {
            loaded=motion::load_performance(set);
            if (loaded->dancers.size()>1) places=std::make_shared<const motion::Formation>(*loaded);
        } catch (const std::exception &e) {why=e.what();}
        std::lock_guard lock(guard);
        if (ticket!=mine) return;
        if (!loaded) {
            state.phase=Status::Idle;
            state.problem=why;
            notes.push_back("Stage: "+why);
            return;
        }
        order.start=std::move(loaded);
        order.places=std::move(places);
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
        Places moved;
        {
            std::lock_guard lock(guard);
            moved=places;
        }
        std::string out="\"enabled\":"+std::string(on()?"true":"false")+",\"library\":"+std::to_string(g)+",\"phase\":\""+phases[s.phase]+"\",\"current\":"+
            std::to_string(s.current)+",\"time\":"+number(s.time)+",\"length\":"+number(s.length)+",\"loop\":"+(s.loop?"true":"false")+",\"dancing\":"+
            std::to_string(s.dancers)+",\"tables\":"+std::to_string(s.totals.tables)+",\"draws\":"+std::to_string(s.totals.draws)+",\"swaps\":"+std::to_string(s.totals.swaps)+
            ",\"meshes\":"+std::to_string(s.totals.meshes)+",\"rigs\":"+std::to_string(s.totals.rigs)+",\"refused\":"+std::to_string(s.totals.refused)+
            ",\"problem\":"+(s.problem.empty()?"null":json_string(s.problem));
        // The stage is 0. Only what somebody moved is listed.
        out+=",\"places\":[";
        bool first=true;
        for (size_t i=0;i<moved.size();++i) if (const auto &p=moved[i];!(p==motion::Spot{})) {
            out+=(first?"":",")+("{\"dancer\":"+std::to_string(i))+",\"x\":"+number(p.x,"%.3f")+",\"y\":"+number(p.y,"%.3f")+",\"z\":"+number(p.z,"%.3f")+",\"turn\":"+number(p.turn,"%.1f")+"}";
            first=false;
        }
        out+="]";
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
    if (words[0]=="place") {
        // Right, up, forward and the turn, or back to where it was.
        uint32_t who{};
        motion::Spot to;
        if (words.size()<3 || !parse(words[1],who) || !(words.size()==3?words[2]=="reset":words.size()==6 && parse(words[2],to.x) &&
            parse(words[3],to.y) && parse(words[4],to.z) && parse(words[5],to.turn))) return wrong("malformed");
        return place(who,to)?Reply{}:wrong("range");
    }
    if (is("options",0)) {
        std::lock_guard lock(guard);
        return {"\"options\":{"+describe(told)+"}"};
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
