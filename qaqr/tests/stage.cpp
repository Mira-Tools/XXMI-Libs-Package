// A made-up game draws characters the way Unreal does, and the stage makes some of them dance. No graphics API.
// with: Mira/rig/observe.cpp Mira/rig/solve.cpp Mira/rig/store.cpp Mira/rig/dancer.cpp Mira/rig/swing.cpp Mira/motion/skeleton.cpp Mira/motion/retarget.cpp Mira/motion/vmd.cpp Mira/motion/library.cpp Mira/motion/performance.cpp Mira/motion/formation.cpp Mira/motion/pmx.cpp Mira/motion/contact.cpp Mira/motion/puppet.cpp Mira/MediaFoundation.cpp Mira/AudioMixer.cpp Mira/AudioDecode.cpp Mira/AudioOutput.cpp Mira/GameVolume.cpp Mira/Audio.cpp Mira/stage/settings.cpp Mira/stage/cast.cpp Mira/stage/director.cpp Mira/stage/soundtrack.cpp Mira/stage/faces.cpp Mira/stage/expressions.cpp
#include "synthetic_character.h"
#include "synthetic_motion.h"
#include "synthetic_face.h"
#include "../../DirectX11/Mira/stage/company.h"
#include "../../DirectX11/Mira/stage/faces.h"
#include <iostream>
#include <stdexcept>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"user32.lib")

using namespace synthetic;
using namespace mira;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";failed=true;}} while(0)
static bool failed;

// Buffers are taken from a pool and only come back after some frames, so their addresses mean nothing for long.
struct Pool {
    std::vector<std::pair<const void *,int>> resting;
    std::vector<std::unique_ptr<char[]>> all;
    const void *take(int frame) {
        for (size_t i=0;i<resting.size();++i) if (resting[i].second+3<frame) {const auto *p=resting[i].first;resting.erase(resting.begin()+ptrdiff_t(i));return p;}
        all.push_back(std::make_unique<char[]>(64));
        return all.back().get();
    }
    void give(const void *p,int frame) {resting.push_back({p,frame});}
};
struct Actor {
    const Character *who;
    float phase;
    Vec3 at;
    bool shown=true;
    std::vector<const void *> tables,before;
    const void *object{};
    char vertices[16]{},indices[16]{}; // identities, shared by copies through `same`
    const Actor *same{};
    std::vector<std::vector<Affine>> game,gameBefore;
    // What the last pass of each section showed.
    std::vector<std::vector<float>> now,old;
    std::vector<uint64_t> id;
    std::vector<bool> swapped;
    uint32_t dancer{};         // whom the stage took it for in this frame
    float world[16]{};
};
// A player that takes a while to open a file and runs a little fast, as real devices do.
struct Tape final:stage::Soundtrack {
    std::filesystem::path file;
    double at{},rate=1;
    int opening{},plays{},seeks{};
    void speed(float value) override {rate=value;}
    bool running{},held{},over{};
    float game=1;              // what is left of the game's sound
    std::string fault;
    void duck(float level) override {game=level;}
    void release() override {game=1;}
    void play(const std::filesystem::path &f,double from,float) override {file=f;at=from;opening=12;running=true;held=false;++plays;}
    void pause(bool p) override {held=p;}
    void seek(double to) override {at=to;opening=3;++seeks;}
    void stop() override {running=false;}
    void volume(float) override {}
    Now now() override {return {running && !opening && !over && fault.empty(),over,at,fault};}
    void pass(double seconds) {
        if (opening) --opening;
        else if (running && !held) at+=seconds*1.01*rate;
    }
};
static std::vector<std::string> split(const std::string &line) {
    std::vector<std::string> words;
    for (size_t at=0;at<line.size();) {const auto end=std::min(line.find(' ',at),line.size());words.push_back(line.substr(at,end-at));at=end+1;}
    return words;
}
struct Game {
    stage::Director &director;
    Pool pool;
    std::vector<std::unique_ptr<Actor>> actors;
    int frame=0;
    Tape *tape{};
    uint32_t swaps{};
    int mismatches{},foreign{},fetches{},torn{};
    // The first pass has no tables of the last frame, every section is drawn for everybody before the next one, and who
    // comes first changes from frame to frame.
    bool sorted{};
    // Nobody tells when a table is written, every table is somewhere else in every frame, and draws come in any order.
    bool loose{};
    std::map<const void *,std::pair<const float *,int>> memory;
    size_t reads{},rereads{},bytes{};
    std::mt19937 dice{5};
    void listen() {
        loose=true;
        director.cast().load=[this](const void *id,float *rows,uint32_t bones) {
            auto &m=memory.at(id);
            ++reads;
            rereads+=m.second==frame;
            m.second=frame;
            std::memcpy(rows,m.first,bones*sizeof(Affine));
            bytes+=bones*sizeof(Affine);
            return true;
        };
    }
    void draw_frame() {
        auto &cast=director.cast();
        ++frame;
        memory.clear();
        reads=bytes=0;
        // All tables are filled before anything is drawn, section by section.
        for (auto &a:actors) if (a->shown) {
            a->gameBefore=std::move(a->game);
            a->game=a->who->fill(a->who->pose(a->who->idle(float(frame)/60+a->phase)));
            for (const auto *p:a->before) if (p) pool.give(p,frame);
            a->before=a->tables;
            a->tables.assign(a->who->ranges.size(),nullptr);
            a->object=pool.take(frame);
            for (size_t s=0;s<a->tables.size();++s) {
                a->tables[s]=pool.take(frame);
                if (loose) {
                    memory[a->tables[s]]={a->game[s][0].m,0};
                    if (s<a->gameBefore.size()) memory[&a->gameBefore[s]]={a->gameBefore[s][0].m,0};
                    continue;
                }
                auto *to=cast.write(a->tables[s]);
                std::memcpy(to,a->game[s][0].m,stage::tableBytes);
                cast.written(a->tables[s]);
            }
        }
        for (auto &a:actors) {a->old=a->now;a->now.assign(a->who->ranges.size(),{});a->id.assign(a->who->ranges.size(),0);a->swapped.assign(a->who->ranges.size(),false);a->dancer=0;}
        swaps=0;
        struct Ask {int pass;Actor *a;size_t s;};
        std::vector<Ask> asks;
        for (int pass=0;pass<4;++pass) for (auto &a:actors) if (a->shown) for (size_t s=0;s<a->tables.size();++s) asks.push_back({pass,a.get(),s});
        if (loose) std::shuffle(asks.begin(),asks.end(),dice);
        else if (sorted) {
            if (frame&1) std::reverse(asks.begin(),asks.end());
            std::stable_sort(asks.begin(),asks.end(),[](const Ask &x,const Ask &y) {return std::pair{(x.pass+1)%4,x.s}<std::pair{(y.pass+1)%4,y.s};});
        }
        for (const auto &[pass,a,s]:asks) {
            const Actor &mesh=a->same?*a->same:*a;
            stage::Draw d;
            d.vertices=mesh.vertices;d.indices=mesh.indices;
            d.range=a->who->ranges[s];
            d.object=a->object;
            // The last pass keeps the current table where the others keep the previous one.
            if (pass==3) {d.slots[0]=a->tables[s];d.slots[1]="other constants";}
            else {d.slots[1]=a->tables[s];d.slots[0]=s<a->before.size()?a->before[s]:nullptr;}
            if (loose) {
                const float world[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, a->at.x,a->at.y,a->at.z,1};
                std::memcpy(a->world,world,sizeof world);
                d.world=a->world;
                d.object=nullptr;
                // Last frame's rows in new memory, as the game may write them again.
                // A layer that knows what the shaders declare leaves other constants out.
                if (pass!=3) d.slots[0]=s<a->gameBefore.size()?&a->gameBefore[s]:nullptr;
                else d.slots[1]=nullptr;
            }
            stage::Answer answer;
            if (!cast.draw(d,answer)) continue;
            if (answer.fetch) {++fetches;cast.geometry(answer.fetch,[m=&a->who->mesh] {return *m;});}
            if (answer.locate) {
                const float world[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, a->at.x,a->at.y,a->at.z,1};
                cast.place(answer.locate,world);
            }
            const auto &current=answer.slots[pass==3?0:1];
            if (!current.id) continue;
            torn+=a->dancer && a->dancer!=answer.actor;            // all of her sections are one dancer's
            a->dancer=answer.actor;
            ++swaps;
            a->swapped[s]=true;
            const std::vector<float> rows(current.rows,current.rows+stage::tableFloats);
            if (a->id[s] && a->id[s]!=current.id) ++mismatches;    // every pass shows the same
            if (a->id[s] && a->now[s]!=rows) ++mismatches;
            a->id[s]=current.id;
            a->now[s]=rows;
            if (pass==1 && answer.slots[0].id && a->old[s].size()) {
                // Last frame's table is the one that was shown last frame, to the bit.
                const auto &used=a->who->tables[s];
                for (size_t i=0;i<used.size();++i) for (int k=0;k<12;++k) if (std::abs(answer.slots[0].rows[i*12+size_t(k)]-a->old[s][i*12+size_t(k)])>1e-3f) {++foreign;i=used.size()-1;break;}
            }
        }
        director.tick(1/60.,false);
        if (tape) tape->pass(1/60.);
    }
    void run(int frames) {for (int i=0;i<frames;++i) {draw_frame();if (frame%4==0) Sleep(1);}}
    // The worker may have to wait for a busy machine, so these frames take their time.
    template<class F> bool until(F done,int frames) {for (int i=0;i<frames*5;++i) {if (done()) return true;run(1);Sleep(1);}return done();}
    bool dancing(const Actor &a) const {return std::any_of(a.swapped.begin(),a.swapped.end(),[](bool b) {return b;});}
    bool whole(const Actor &a) const {return std::all_of(a.swapped.begin(),a.swapped.end(),[](bool b) {return b;});}
};

// Everybody on screen stands still in the pose of one frame, whoever that is and whether the skeleton is known. Who comes
// later does not, and who was away for long goes on as well.
static void stand_still(Game &g,Actor &newcomer,Actor &walker) {
    auto &d=g.director;
    newcomer.shown=false;
    g.run(95);
    std::vector<Actor *> here;
    for (auto &a:g.actors) if (a->shown) here.push_back(a.get());
    CHECK(here.size()>1 && g.swaps==0);
    const int mismatches=g.mismatches,foreign=g.foreign;
    const auto reads=g.rereads;
    d.hold(true);
    CHECK(d.on());
    int waited=0;
    while (!g.whole(*here[0]) && waited++<5) g.run(1);
    // All of them from the same frame, which is the one before this.
    std::vector<std::vector<std::vector<float>>> kept;
    for (const auto *a:here) {
        CHECK(g.whole(*a));
        for (size_t s=0;s<a->now.size();++s) CHECK(!std::memcmp(a->now[s].data(),a->gameBefore[s][0].m,stage::tableBytes));
        kept.push_back(a->now);
    }
    const auto still=[&] {
        bool same=true;
        for (size_t i=0;i<here.size();++i) if (here[i]->shown) same=same && here[i]->now==kept[i];
        return same;
    };
    for (int i=0;i<40;++i) {
        g.run(1);
        if (!still()) {CHECK(!"they stand still");break;}
    }
    CHECK(g.reads==0); // nothing is looked at any more
    newcomer.shown=true;
    g.run(20);
    CHECK(still() && !g.dancing(newcomer));
    // The view turns away for a moment.
    walker.shown=false;
    g.run(30);
    walker.shown=true;
    g.run(3);
    CHECK(still());
    // Out of sight for long enough to be forgotten.
    walker.shown=false;
    g.run(100);
    walker.shown=true;
    g.run(3);
    CHECK(!g.dancing(walker) && g.whole(*here[here[0]==&walker?1:0]));
    d.hold(false);
    g.run(2);
    CHECK(g.swaps==0);
    g.run(2);
    CHECK(!d.posing() && g.mismatches==mismatches && g.foreign==foreign && g.rereads==reads);
}

// Doubles of a character, bone for bone in the same pose. Each dances a part of its own from head to foot, whoever is
// drawn first and whoever comes and goes beside them, and the character of the player leads.
static void doubles(Game &g,Actor &player,Actor &twin,Actor &late,Actor &passer) {
    auto &d=g.director;
    const auto place=[](const std::unique_ptr<Actor> &p,const Actor &who) {return p.get()==&who;};
    // The double is drawn before the player, and somebody else before both.
    std::sort(g.actors.begin(),g.actors.end(),[&](const auto &x,const auto &y) {
        const auto rank=[&](const auto &p) {return place(p,passer)?0:place(p,twin)?1:place(p,player)?2:place(p,late)?3:4;};
        return rank(x)<rank(y);
    });
    twin.phase=late.phase=player.phase;
    player.at={0,0,300};twin.at={0,120,300};late.at={0,-120,300};passer.at={400,0,300};
    const int mismatches=g.mismatches,foreign=g.foreign,torn=g.torn;
    const auto steady=[&](const char *what) {if (g.mismatches!=mismatches || g.foreign!=foreign || g.torn!=torn) {std::cerr<<what<<": "<<g.mismatches-mismatches<<" "<<g.foreign-foreign<<" "<<g.torn-torn<<"\n";failed=true;}};
    const auto begin=[&](const char *set,uint32_t dancers) {
        CHECK(d.play(set) && g.until([&] {return d.status().phase==stage::Status::Playing;},600));
        g.run(40);
        CHECK(d.status().dancers==dancers);
    };
    for (const auto &[name,value]:{std::pair{"stop_on_move","on"},{"fade","0"},{"squad","off"}}) d.option(name,value);
    for (auto &a:g.actors) a->shown=false;
    g.run(95);
    player.shown=twin.shown=passer.shown=true;
    stage::company().gather(player.at.x,player.at.y,player.at.z);
    CHECK(g.until([&] {size_t known{};for (const auto &p:d.crowd()) known+=p.rig!=0;return known==3;},2500));
    CHECK(!stage::company().dancing);
    begin("1 Solo",1);
    CHECK(g.whole(player) && !g.dancing(twin) && !g.dancing(passer) && stage::company().dancing);
    steady("a solo");
    // One more comes into view in the middle of the dance, and goes again.
    late.shown=true;
    g.run(60);
    CHECK(g.whole(player) && !g.dancing(twin) && !g.dancing(late));
    steady("a solo with two doubles");
    late.shown=false;
    g.run(60);
    CHECK(g.whole(player) && !g.dancing(twin));
    d.option("squad","on");
    g.run(60);
    CHECK(g.whole(player) && g.whole(twin) && g.whole(passer) && d.status().dancers==3);
    late.shown=true;
    g.run(60);
    CHECK(g.whole(late) && d.status().dancers==4);
    steady("a dance of four");
    // Whose tables came first is gone.
    passer.shown=false;
    g.run(60);
    CHECK(g.whole(player) && g.whole(twin) && g.whole(late) && d.status().dancers==3);
    steady("one less");
    d.stop();
    g.run(30);
    CHECK(!stage::company().dancing);
    d.option("squad","off");
    late.shown=false;
    g.run(95);
    // Two parts: the first one is the player's.
    begin("2 Duet",2);
    CHECK(g.whole(player) && g.whole(twin) && player.now!=twin.now && math::distance(d.view().origin,player.at)<.01f);
    const auto hers=d.part(player.dancer);
    for (int i=0;i<120;++i) {
        g.run(1);
        if (d.part(player.dancer)!=hers || !g.whole(twin) || d.part(twin.dancer)==hers) {CHECK(!"everybody keeps the part");break;}
    }
    CHECK(hers==size_t(0));
    steady("a duet");
    // A tool still gives the lead to whom it wants.
    d.lead(twin.dancer);
    g.run(30);
    CHECK(d.part(twin.dancer)==size_t(0) && d.part(player.dancer)==size_t(1));
    d.lead(0);
    d.stop();
    g.run(30);
    stage::company().leave();
    CHECK(g.swaps==0);
}

int main() {
    std::cout<<std::unitbuf;
    const auto folder=std::filesystem::absolute("stage-case");
    std::filesystem::remove_all(folder); // made by this test only
    std::filesystem::create_directories(folder);
    const auto dance=dance_motion(1);
    save_vmd(folder/"MMD"/"1 Solo"/"motion.vmd",dance);
    auto second=dance_motion(2);
    motion::Vmd film;
    film.camera.keys={{0,-45,{0,10,0},{0,0,0},30},{240,-20,{0,12,0},{0,1,0},40}};
    save_vmd(folder/"MMD"/"2 Duet"/"a.vmd",dance);
    save_vmd(folder/"MMD"/"2 Duet"/"b.vmd",second);
    save_vmd(folder/"MMD"/"2 Duet"/"view.vmd",film);
    std::ofstream(folder/"MMD"/"2 Duet"/"set.ini")<<"[set]\nname=Duet\nmotion=a.vmd\nmotion2=b.vmd\ncamera=view.vmd\nmusic=song.mp3\naudio_offset=-0.5\n";
    std::ofstream(folder/"MMD"/"2 Duet"/"song.mp3")<<"only its name counts here";
    std::ofstream(folder/"mira-stage.ini")<<"[stage]\nenabled=on\nfade=0.1\ncloth=live\n";
    static std::vector<std::string> lines;
    auto player=std::make_unique<Tape>();
    auto *const tape=player.get();
    static stage::Director director(folder,std::move(player),nullptr,[](const std::string &s) {lines.push_back(s);std::cout<<s<<"\n";});
    director.reload();
    CHECK(director.on());

    const auto list=styles();
    static const Character tall(list[0]),child(list[1]);
    Game game{director};
    game.tape=tape;
    for (int i=0;i<3;++i) game.actors.push_back(std::make_unique<Actor>());
    auto &a=*game.actors[0],&copy=*game.actors[1],&other=*game.actors[2];
    a.who=copy.who=&tall;other.who=&child;
    copy.same=&a;
    a.phase=0;copy.phase=7.3f;other.phase=2;
    a.at={1000,2000,300};copy.at={1200,2000,300};other.at={800,2000,300};

    // Rigs appear by themselves while nobody dances, one mesh after the other.
    CHECK(game.until([&] {size_t known{};for (const auto &p:director.crowd()) known+=p.rig!=0;return known==3;},1500));
    std::cout<<"three characters known after "<<game.frame<<" frames, "<<game.fetches<<" meshes read\n";
    CHECK(game.fetches==2 && game.swaps==0);
    uint32_t generation{};
    CHECK(director.library(generation).size()==2 && generation);

    // One copy dances. The other one, the same mesh with other tables, is left alone.
    CHECK(!director.play(9) && director.play("1 Solo"));
    CHECK(game.until([&] {return director.status().phase==stage::Status::Playing;},600));
    game.run(30);
    const bool first=game.dancing(a);
    CHECK(first!=game.dancing(copy) && !game.dancing(other));
    const auto &solo=first?a:copy;
    CHECK(game.whole(solo) && director.status().dancers==1);
    // Hair follows the head of the dance and keeps the sway of its own copy.
    const int hair=tall.find("Hair2_3"),head=tall.find("Head");
    for (size_t s=0;s<tall.tables.size();++s) {
        const auto &t=tall.tables[s];
        const auto h=std::find(t.begin(),t.end(),hair),k=std::find(t.begin(),t.end(),head);
        if (h==t.end() || k==t.end()) continue;
        const auto at=[&](const float *rows,auto it) {return rig::load(rows+size_t(it-t.begin())*12);};
        Affine ownBack,newBack;
        rig::invert(at(solo.game[s][0].m,k),ownBack);
        rig::invert(at(solo.now[s].data(),k),newBack);
        const auto own=rig::mul(ownBack,at(solo.game[s][0].m,h)),shown=rig::mul(newBack,at(solo.now[s].data(),h));
        for (int i=0;i<12;++i) CHECK(std::abs(own.m[i]-shown.m[i])<2e-2f);
    }
    game.run(120);
    CHECK(game.mismatches==0 && game.foreign==0);

    // Everyone dances the same.
    CHECK(director.option("squad","on") && !director.option("squad","maybe") && !director.option("nothing","1"));
    game.run(60);
    CHECK(game.whole(a) && game.whole(copy) && game.whole(other) && director.status().dancers==3);
    CHECK(game.mismatches==0 && game.foreign==0);
    // Pause holds the clock, seek moves it, a loop starts over.
    director.pause(true);
    game.run(5);
    const double held=director.status().time;
    game.run(20);
    CHECK(director.status().phase==stage::Status::Paused && director.status().time==held);
    director.pause(false);
    director.loop(true);
    director.seek(7.5);
    game.run(60);
    CHECK(director.status().time<1.5 && director.status().phase==stage::Status::Playing);
    // Somebody leaves the screen and comes back.
    other.shown=false;
    game.run(60);
    CHECK(director.status().dancers==2 && game.whole(a));
    other.shown=true;
    game.run(120);
    CHECK(director.status().dancers==3 && game.whole(other));
    director.stop();
    game.run(30);
    CHECK(game.swaps==0 && director.status().phase==stage::Status::Idle);
    director.option("squad","off");

    // The camera moves away: another mesh with the same skeleton takes over at once.
    static const Character far_away([&] {auto s=list[0];s.sections=3;return s;}());
    auto &distant=*(game.actors.emplace_back(std::make_unique<Actor>()));
    distant.who=&far_away;
    distant.at=a.at;
    CHECK(game.until([&] {size_t known{};for (const auto &p:director.crowd()) known+=p.rig!=0;return known==4;},1500));
    distant.shown=copy.shown=other.shown=false;
    game.run(95);
    director.play("1 Solo");
    CHECK(game.until([&] {return director.status().phase==stage::Status::Playing && game.whole(a);},600));
    game.run(30);
    a.shown=false;distant.shown=true;
    game.run(5);
    CHECK(game.whole(distant));
    // A look away of half a second hands the dance to nobody else.
    distant.shown=false;other.shown=true;
    game.run(30);
    CHECK(!game.dancing(other));
    distant.shown=true;
    game.run(5);
    CHECK(game.whole(distant) && !game.dancing(other));
    // The other mesh goes on with the dance as it is, without a fade from the game's pose.
    director.option("fade","3");
    const auto hand=[](const Actor &p,bool shown) {
        const int j=p.who->find("L_Hand");
        for (size_t s=0;s<p.who->tables.size();++s) {
            const auto &t=p.who->tables[s];
            if (const auto it=std::find(t.begin(),t.end(),j);it!=t.end()) {
                const size_t slot=size_t(it-t.begin());
                return rig::transform(shown?rig::load(p.now[s].data()+slot*12):p.game[s][slot],p.who->joints[size_t(j)].at);
            }
        }
        return Vec3{};
    };
    director.stop();
    game.run(200);
    other.shown=false;
    game.run(95);
    director.play("1 Solo");
    CHECK(game.until([&] {return director.status().phase==stage::Status::Playing;},600));
    director.pause(true);
    director.seek(3);
    game.run(300);
    const auto danced=hand(distant,true);
    CHECK(math::distance(danced,hand(distant,false))>10);
    distant.shown=false;a.shown=true;
    game.run(6);
    CHECK(game.whole(a) && math::distance(hand(a,true),danced)<2);
    a.shown=false;distant.shown=true;
    game.run(6);
    CHECK(game.whole(distant) && math::distance(hand(distant,true),danced)<.5f);
    director.pause(false);
    director.option("fade","0.1");
    other.shown=true;
    distant.shown=false;
    game.run(100);
    CHECK(game.whole(other));
    director.stop();
    game.run(30);
    a.shown=copy.shown=true;
    game.run(95);
    CHECK(game.mismatches==0 && game.foreign==0);

    // Two parts and a camera. The stage stands where the first dancer stands and faces its way.
    const auto ask=[&](const std::string &line) {
        const auto r=director.command(split(line));
        return r.error?std::string("error ")+r.error:r.fields;
    };
    CHECK(tape->plays==0); // the solo has no music
    CHECK(ask("play "+std::to_string(generation)+" 1").empty());
    CHECK(game.until([&] {return director.view().placed && director.view().playing;},600));
    game.run(60);
    CHECK(director.status().dancers==2);
    const auto view=director.view();
    const auto eye=stage::to_world(view);
    CHECK((math::distance(view.origin,a.at)<.01f || math::distance(view.origin,copy.at)<.01f) && dot(view.ahead,tall.front)>.99f);
    // It looks at the dancer from the front.
    CHECK(dot(eye.position-view.origin,view.ahead)>100 && dot(eye.forward,view.ahead)<-.5f && eye.up.z>.7f);
    const auto pose=stage::to_metres(eye);
    const auto seen=rotate(pose.rotation,{0,0,1}),over=rotate(pose.rotation,{0,1,0});
    CHECK(math::distance(seen,{eye.forward.y,eye.forward.z,eye.forward.x})<1e-4f && math::distance(over,{eye.up.y,eye.up.z,eye.up.x})<1e-4f && std::abs(pose.position.y*100-eye.position.z)<.01f);
    CHECK(dot(cross(eye.right,eye.up),eye.forward)>.99f);
    // The clock leans on what is heard, the music starts at its offset, and both stop, jump and go on together.
    const auto apart=[&] {return std::abs(director.status().time-.5-tape->at);};
    CHECK(tape->plays==1 && tape->file.filename()=="song.mp3" && tape->running && apart()<.05);
    // The game's own sound steps back while the music is heard, and comes back in a pause.
    CHECK(tape->game==.25f);
    CHECK(ask("option game_volume 0.5").empty() && ask("option game_volume 2")=="error range");
    game.run(2);
    CHECK(tape->game==.5f);
    director.pause(true);
    game.run(20);
    CHECK(tape->held && apart()<.05 && tape->game==1);
    director.pause(false);
    director.seek(4);
    game.run(30);
    CHECK(!tape->held && tape->seeks==1 && tape->at>3.5 && tape->at<4.1 && apart()<.05 && tape->game==.5f);
    director.seek(5);
    for (int i=0;i<30;++i) {game.run(1);CHECK(i<2 || tape->game==.5f);} // also while the file is opened again
    director.seek(0);
    game.run(10);
    CHECK(!tape->running && tape->game==1); // half a second of the motion comes before the music
    game.run(60);
    CHECK(tape->plays==2 && tape->running && apart()<.05 && tape->game==.5f);
    tape->over=true; // shorter than the dance
    game.run(2);
    CHECK(tape->game==1 && director.status().phase==stage::Status::Playing);
    tape->over=false;
    tape->fault="cannot be decoded";
    game.run(2);
    CHECK(tape->game==1);
    tape->fault.clear();
    game.run(2);
    CHECK(tape->game==.5f);
    director.option("volume","0");
    game.run(2);
    CHECK(tape->game==1);
    director.option("volume","0.6");
    director.option("game_volume","0.25");
    // Walking away ends it.
    a.at.x+=80;copy.at.x+=80;other.at.x+=80;
    game.run(90);
    CHECK(game.swaps==0 && lines.back().find("moved")!=std::string::npos && !tape->running && tape->game==1);

    director.library(generation);
    CHECK(director.command({}).fields.find("\"sets\":[{\"index\":0,\"id\":\"1 Solo\"")!=std::string::npos);
    CHECK(ask("cast").find("\"state\":\"ready\"")!=std::string::npos && ask("status").find("\"phase\":\"idle\"")!=std::string::npos && ask("status").find("sets")==std::string::npos);
    // A camera without a dance stands around the one who would lead, and nobody moves.
    save_vmd(folder/"MMD"/"3 View"/"camera.vmd",film);
    director.reload();
    CHECK(game.until([&] {return director.library(generation).size()==3;},200) && director.play("3 View"));
    CHECK(game.until([&] {return director.view().placed && director.view().playing;},600));
    CHECK(game.swaps==0 && director.status().dancers==0 && (math::distance(director.view().origin,a.at)<.01f || math::distance(director.view().origin,copy.at)<.01f));
    director.stop();
    game.run(30);
    const auto current=std::to_string(generation);
    CHECK(ask("play 99 0")=="error stale" && ask("play x 0")=="error malformed" && ask("play 1")=="error malformed" && ask("dance")=="error malformed" &&
          ask("play "+current+" 7")=="error not_found");
    CHECK(ask("option cloth stable").empty() && ask("option cloth silk")=="error range" && ask("seek nan")=="error malformed" && ask("lead auto").empty() && ask("loop off").empty());

    // The stage and its dancers, moved by a tool.
    const auto at=[&](const Actor &p,const char *name) {
        const int j=p.who->find(name);
        for (size_t s=0;s<p.who->tables.size();++s) {
            const auto &t=p.who->tables[s];
            if (const auto it=std::find(t.begin(),t.end(),j);it!=t.end() && p.now[s].size())
                return p.at+rig::transform(rig::load(p.now[s].data()+size_t(it-t.begin())*12),p.who->joints[size_t(j)].at);
        }
        CHECK(!"shown by its tables");
        return Vec3{};
    };
    const auto close=[](Vec3 p,Vec3 q,float e) {return math::distance(p,q)<e;};
    const auto begin=[&](const char *set) {
        CHECK(director.play(set) && game.until([&] {return director.status().phase==stage::Status::Playing;},600));
        game.run(40);
    };
    director.option("stop_on_move","off");
    other.shown=false;
    begin("1 Solo");
    director.pause(true);
    game.run(5);
    const auto &star=game.dancing(a)?a:copy;
    const auto right=star.who->right,front=star.who->front,hips=at(star,"Pelvis")-star.at;
    CHECK(ask("place 1 0 0 0.5 0").empty());
    game.run(30);
    CHECK(close(at(star,"Pelvis"),star.at+hips+front*50,.5f));
    // A dancer's own place is counted on the moved stage, and the camera goes along with that.
    CHECK(ask("place 0 1 0 0 90").empty());
    game.run(60);
    CHECK(close(at(star,"Pelvis"),star.at+right*150+right*dot(hips,front)-front*dot(hips,right)+Vec3{0,0,hips.z},.5f));
    CHECK(close(director.view().origin,star.at+right*100,.1f) && dot(director.view().ahead,right)>.999f);
    CHECK(ask("place 1 9 0 0 0")=="error range" && ask("place 20 0 0 0 0")=="error range" && ask("place 1 0 0")=="error malformed" && ask("place 1 a 0 0 0")=="error malformed");
    CHECK(ask("status").find("\"places\":[{\"dancer\":0,\"x\":1.000,\"y\":0.000,\"z\":0.000,\"turn\":90.0},{\"dancer\":1,")!=std::string::npos);
    Sleep(1100);
    const auto file=[&] {std::ifstream in(folder/"mira-stage.ini",std::ios::binary);return std::string(std::istreambuf_iterator<char>(in),{});};
    CHECK(game.until([&] {return file().find("place1=0.000,0.000,0.500,0.0")!=std::string::npos;},200));
    CHECK(file().starts_with("[stage]\r\nenabled=on\r\nfade=0.1\r\ncloth=live\r\n") && stage::parse_settings(file(),nullptr).places[0]==(motion::Spot{1,0,0,90}));
    CHECK(ask("place 0 reset").empty() && ask("place 1 reset").empty());
    game.run(60);
    CHECK(close(at(star,"Pelvis"),star.at+hips,.5f));
    director.stop();
    game.run(30);

    // Hands that touch: one the dancer's own hip, one the hand of a partner.
    std::filesystem::create_directories(folder/"MMD"/"4 Touch");
    for (const char *name:{"a.vmd","b.vmd"}) std::filesystem::copy_file(folder/"MMD"/"2 Duet"/name,folder/"MMD"/"4 Touch"/name);
    std::ofstream(folder/"MMD"/"4 Touch"/"set.ini")<<"[set]\nmotion=a.vmd\nmotion2=b.vmd\nloop=on\n[contact hip]\nhand=left\nto=Bip001_Pelvis\noffset=-0.1,0.1,0.1\nuntil=2\n"
        "[contact palms]\ndancer=2\nhand=right\nto=1:Bip001_L_Hand\nfrom=3.5\n[contact wing]\nhand=left\nto=Bip001_Wing\n";
    director.reload();
    CHECK(game.until([&] {return director.library(generation).size()==4;},200));
    const size_t said=lines.size();
    begin("4 Touch");
    CHECK(std::any_of(lines.begin()+ptrdiff_t(said),lines.end(),[](const auto &l) {return l.find("2 of 3 contacts, contact wing left out")!=l.npos;}));
    CHECK(game.dancing(a) && game.dancing(copy));
    // The dancers by number, known by how far apart they stand from the place of the performance.
    const Actor &one=director.status().dancers==2 && math::distance(director.view().origin,a.at)<1?a:copy,&two=&one==&a?copy:a;
    const auto rest=[&](const char *name) {return tall.joints[size_t(tall.find(name))].at;};
    const float arm=math::distance(rest("R_UpperArm"),rest("R_Forearm"))+math::distance(rest("R_Forearm"),rest("R_Hand"));
    float off=0,touch=0;
    int within=0;
    director.seek(1);
    for (int i=0;i<90;++i) {
        game.run(1);
        if (i>5 && i<35) off=std::max(off,std::abs(math::distance(at(one,"L_Hand"),at(one,"Pelvis"))-std::sqrt(3.f)*10));
    }
    director.seek(3.8);
    for (int i=0;i<240;++i) {
        game.run(1);
        // The partner's arm is as long as it is.
        if (i<5 || math::distance(at(one,"L_Hand"),at(two,"R_UpperArm"))>arm*.97f) continue;
        ++within;
        touch=std::max(touch,math::distance(at(one,"L_Hand"),at(two,"R_Hand")));
    }
    // The joints of a skeleton that was worked out are not where the modeller had them, to a centimetre or two.
    std::cout<<"a hand misses the hip by "<<off<<" cm and, in reach for "<<within<<" of 235 frames, the partner's hand by "<<touch<<" cm at most\n";
    CHECK(off<2.5f && within>10 && touch<2.5f);
    director.stop();
    game.run(30);

    // How a performance is played. The motion and its music keep together at every speed and over every start.
    const auto set=[&](const char *name,double value) {CHECK(director.option(name,std::to_string(value)));};
    CHECK(ask("option speed 9")=="error range" && ask("option stride -1")=="error range" && ask("option audio_offset 5000")=="error range" && ask("option blend x")=="error range");
    director.option("loop","on");
    director.option("squad","off");
    begin("2 Duet");
    const double length=director.status().length;
    CHECK(std::abs(length-8)<1e-9);
    for (const double speed:{2.,.5,1.}) {
        set("speed",speed);
        game.run(20);
        CHECK(tape->rate==speed);
        double was=director.status().time,gone=0,worst=0;
        int starts=0;
        for (int i=0;i<900;++i) {
            game.run(1);
            const double now=director.status().time;
            starts+=now<was;
            gone+=now<was?now+length-was:now-was;
            was=now;
            // The music has an offset of half a second, so the first moments of every round are silent.
            if (tape->running && !tape->opening) worst=std::max(worst,std::abs(now-.5-tape->at));
        }
        std::cout<<"speed "<<speed<<": "<<gone<<" s in 15 s, "<<starts<<" starts over, the music off by up to "<<worst*1000<<" ms\n";
        CHECK(worst<.06 && starts && std::abs(gone-15*speed)<.25+.3*starts*speed);
    }
    // Headphones that lag: the music is taken ahead, and the motion goes on without a step.
    director.seek(3);
    game.run(60);
    const double before_lag=director.status().time;
    set("audio_offset",180);
    game.run(2);
    CHECK(director.status().time-before_lag<.05 && director.status().time>=before_lag);
    game.run(60);
    CHECK(std::abs(director.status().time-.5+.18-tape->at)<.05);
    CHECK(ask("options").find("\"speed\":1,\"audio_offset\":180,\"stride\":1,\"spacing\":1,\"blend\":0.25,")!=std::string::npos && ask("options").find("\"cloth\":\"live\"")!=std::string::npos);
    set("audio_offset",0);

    // Where a performance starts over, jumps or gives way to another one the bodies turn there, and no joint faster
    // than half a turn within the time for it. The camera is there at once.
    const auto joints=[&] {
        std::map<std::pair<uint32_t,size_t>,Quat> out;
        for (const auto &c:director.cast().actors()) if (auto *d=director.cast().dancer(c.id))
            for (size_t i=0;i<d->pose().size();++i) out[{c.id,i}]=d->pose()[i].rotation;
        return out;
    };
    std::map<std::pair<uint32_t,size_t>,Quat> was;
    const auto fastest=[&](int frames) { // degrees per second
        float most=0;
        for (int i=0;i<frames;++i) {
            game.run(1);
            const auto now=joints();
            for (const auto &[k,q]:now) if (const auto it=was.find(k);it!=was.end()) most=std::max(most,2*std::acos(std::clamp(std::abs(dot(it->second,q)),0.f,1.f))*60*180/math::pi);
            was=now;
        }
        return most;
    };
    begin("1 Solo");
    director.seek(2);
    game.run(40);
    was=joints();
    const float dance_alone=fastest(120);
    float seam[2]{},change[2]{};
    for (const int blended:{0,1}) {
        set("blend",blended?.25:0);
        director.seek(7.8);
        game.run(30);
        CHECK(director.status().time<1 || director.status().time>7.9);
        director.seek(7.5);
        game.run(25);
        was=joints();
        seam[blended]=fastest(30);
        CHECK(director.status().time<1);
        director.seek(4);
        game.run(30);
        was=joints();
        CHECK(director.play("4 Touch"));
        for (int i=0;i<60;++i) {
            change[blended]=std::max(change[blended],fastest(1));
            CHECK(!blended || game.dancing(a) || game.dancing(copy)); // nobody falls back into the game's pose
        }
        CHECK(director.status().dancers==2);
        begin("1 Solo");
    }
    const float limit=dance_alone+1.5f*180/.25f;
    std::cout<<"joints turn by up to "<<dance_alone<<" degrees a second in the dance, by "<<seam[1]<<" where it starts over and "<<seam[0]<<" without a blend, by "
        <<change[1]<<" into another work and "<<change[0]<<" without\n";
    CHECK(seam[1]<limit && seam[1]<seam[0]*.5f && change[1]<limit);
    // Hair and skirts on springs, over starts, jumps and changes of hands, and with everybody at once.
    director.option("cloth","swing");
    director.option("squad","on");
    game.run(200);
    director.seek(7.8);
    game.run(60);
    CHECK(game.whole(a) && game.whole(copy) && game.mismatches==0 && game.foreign==0);
    director.option("squad","off");
    director.option("cloth","live");
    director.stop();
    game.run(30);

    // Two in a line, 10 units apart. More distance moves them, not the middle between them, nor what they do.
    for (const int side:{-1,1}) {
        auto line=dance_motion(3);
        for (auto &k:line.bones["全ての親"].keys) k={k.frame,{float(5*side),0,0},{0,0,0,1},{}};
        save_vmd(folder/"MMD"/"5 Line"/(side<0?"a.vmd":"b.vmd"),line);
    }
    director.reload();
    CHECK(game.until([&] {return director.library(generation).size()==5;},200));
    set("blend",0);
    begin("5 Line");
    director.pause(true);
    director.seek(3);
    game.run(5);
    const auto placed=[&] {return std::pair{at(a,"Pelvis"),at(copy,"Pelvis")};};
    const auto [a1,b1]=placed();
    set("spacing",1.5);
    game.run(5);
    const auto [a2,b2]=placed();
    const auto first_way=a2-a1,second_way=b2-b1;
    std::cout<<"half as much distance again moves the two by "<<std::abs(dot(first_way,right))<<" and "<<std::abs(dot(second_way,right))<<" cm\n";
    CHECK(close(first_way+second_way,{0,0,0},.1f) && std::abs(first_way.z)<.01f && std::abs(dot(first_way,front))<.1f);
    CHECK(std::abs(std::abs(dot(first_way,right))-2.5f*director.cast().dancer(director.cast().actors()[0].id)->unit())<.3f);
    const auto unmoved=director.view();
    set("spacing",1);
    set("stride",1.5);
    game.run(5);
    // Longer steps take the stage of the camera along.
    CHECK(std::abs(director.view().across-unmoved.across*1.5f)<1e-3f && director.view().up==unmoved.up);
    const auto [a3,b3]=placed();
    CHECK(math::distance(b3,a3)>math::distance(b1,a1)+1);
    set("stride",1);
    set("blend",.25);
    director.option("loop","off");
    director.pause(false);
    director.stop();
    game.run(30);
    CHECK(game.mismatches==0 && game.foreign==0);

    // The mouse takes a hand. Two dance the same, so the difference is what it does.
    director.option("squad","on");
    begin("1 Solo");
    CHECK(game.dancing(a) && game.dancing(copy));
    const auto pulled=[&](const char *name) {return at(a,name)-a.at-(at(copy,name)-copy.at);};
    CHECK(close(pulled("L_Hand"),{0,0,0},.05f));
    Vec3 shift{};
    director.sight=[&](stage::Sight &s) {
        s.origin=at(a,"L_Hand")+front*400+shift;
        s.direction=s.ahead=front*-1;
        return true;
    };
    director.pause(true);
    game.run(3);
    const auto held_at=at(a,"L_Hand");
    const auto way=at(a,"Spine1")-held_at,across=way-front*dot(way,front);
    const auto pull=across*(15/std::max(math::distance(across,{0,0,0}),1.f));
    director.sight=[&](stage::Sight &s) {s.origin=held_at+front*400+shift;s.direction=s.ahead=front*-1;return true;};
    director.drag(true,true);
    director.pause(false);
    shift=pull;
    for (int i=0;i<40;++i) {director.drag(true,false);game.run(1);}
    std::cout<<"pulled by "<<math::distance(pull,{0,0,0})<<" cm, moved by "<<math::distance(pulled("L_Hand"),{0,0,0})<<" cm\n";
    CHECK(close(pulled("L_Hand"),pull,3) && close(pulled("Pelvis"),{0,0,0},.05f));
    director.drag(false,false);
    game.run(10);
    CHECK(!close(pulled("L_Hand"),{0,0,0},.2f));
    CHECK(game.until([&] {return close(pulled("L_Hand"),{0,0,0},.05f);},300));
    director.sight=nullptr;
    director.option("squad","off");
    director.stop();
    game.run(30);
    CHECK(game.mismatches==0 && game.foreign==0);

    CHECK(ask("off").empty());
    CHECK(!director.on());
    other.shown=true;
    stand_still(game,other,copy);
    CHECK(!director.on());
    CHECK(ask("on").empty());
    distant.who=&tall;
    distant.same=&a;
    for (const bool sorted:{false,true}) {
        game.sorted=sorted;
        doubles(game,a,copy,distant,other);
    }
    CHECK(ask("off").empty());

    // Where tables are read on demand. Two copies and an image that one of them leaves behind, in one place.
    static stage::Director reader(folder,std::make_unique<Tape>(),nullptr,[](const std::string &s) {lines.push_back(s);std::cout<<s<<"\n";});
    std::filesystem::remove_all(folder/"mira-rigs");
    reader.reload();
    Game crowd{reader};
    crowd.listen();
    for (int i=0;i<4;++i) {
        crowd.actors.push_back(std::make_unique<Actor>());
        auto &who=*crowd.actors.back();
        who.who=i==3?&child:&tall;
        if (i && i<3) who.same=crowd.actors[0].get();
        who.phase=float(i)*3.1f;
        who.at={1000,2000+300.f*float(i),300};
    }
    CHECK(crowd.until([&] {size_t known{};for (const auto &p:reader.crowd()) known+=p.rig!=0;return known==4;},2500));
    crowd.run(5);
    CHECK(crowd.reads==0);
    // An image of the first one appears in its place, and another copy beside it.
    crowd.actors[1]->at=crowd.actors[0]->at+Vec3{0,40,0};
    crowd.actors[2]->at=crowd.actors[0]->at;
    crowd.run(5);
    CHECK(reader.play("1 Solo") && crowd.until([&] {return reader.status().phase==stage::Status::Playing;},600));
    crowd.run(3);
    const Actor *chosen{};
    for (const auto &p:crowd.actors) if (crowd.dancing(*p)) chosen=p.get();
    CHECK(chosen && chosen!=crowd.actors[3].get());
    for (int i=0;i<200 && chosen;++i) {
        crowd.run(1);
        for (const auto &p:crowd.actors) if (crowd.whole(*p)!=(p.get()==chosen) || crowd.dancing(*p)!=(p.get()==chosen)) {CHECK(!"the dance stays with its copy");i=200;break;}
    }
    CHECK(crowd.mismatches==0 && crowd.foreign==0 && crowd.rereads==0);
    CHECK(crowd.reads<=6*tall.ranges.size());
    std::cout<<"one of three in a place: "<<crowd.reads<<" tables read a frame, "<<crowd.bytes/1024<<" KB\n";
    reader.option("squad","on");
    crowd.run(120);
    CHECK(reader.status().dancers==4 && std::all_of(crowd.actors.begin(),crowd.actors.end(),[&](const auto &p) {return crowd.whole(*p);}));
    for (auto &p:crowd.actors) p->at.x+=12; // the game walks them all
    crowd.run(30);
    CHECK(reader.status().dancers==4 && crowd.mismatches==0 && crowd.foreign==0 && crowd.rereads==0);
    // Who dances stands still in the pose of the dance, and is back in it afterwards.
    reader.hold(true);
    crowd.run(3);
    const auto stopped=crowd.actors[0]->now;
    crowd.run(20);
    CHECK(crowd.actors[0]->now==stopped && std::all_of(crowd.actors.begin(),crowd.actors.end(),[&](const auto &p) {return crowd.whole(*p);}));
    reader.hold(false);
    crowd.run(3);
    CHECK(crowd.actors[0]->now!=stopped && reader.status().phase==stage::Status::Playing && reader.status().dancers==4 && crowd.mismatches==0 && crowd.foreign==0);
    reader.stop();
    crowd.run(30);
    CHECK(crowd.swaps==0);
    for (int i=0;i<3;++i) crowd.actors[size_t(i)]->at={1000,2000+300.f*float(i),300};
    stand_still(crowd,*crowd.actors[3],*crowd.actors[1]);
    CHECK(reader.on() && reader.idle());
    Actor &first_of_all=*crowd.actors[0],&second_of_all=*crowd.actors[1],&third_of_all=*crowd.actors[2],&fourth_of_all=*crowd.actors[3];
    doubles(crowd,first_of_all,second_of_all,third_of_all,fourth_of_all);

    // A second session reads the rigs from the cache.
    static stage::Director again(folder,stage::make_soundtrack(),nullptr,[](const std::string &s) {lines.push_back(s);std::cout<<s<<"\n";});
    again.reload();
    Game later{again};
    later.actors.push_back(std::make_unique<Actor>());
    later.actors[0]->who=&tall;
    CHECK(later.until([&] {const auto c=again.crowd();return !c.empty() && c[0].rig;},200));
    std::cout<<"known from the cache after "<<later.frame<<" frames\n";

    // Expressions. The block of a face is recognised by the places of its vertices, which never change.
    stage::FaceBlock block{};
    for (uint32_t i=0;i<128;++i) block.places[i]=std::min(i,40u)*100;
    const uint64_t face=stage::face_key(block);
    CHECK(face && stage::face_keys(block)==40);
    block.weights[3]=.5f;block.weights[7]=.25f;block.weights[9]=1;
    CHECK(stage::face_key(block)==face);
    auto other_block=block;
    other_block.places[20]=1950;
    CHECK(stage::face_key(other_block)!=face);
    other_block.places[20]=5;
    CHECK(stage::face_key(other_block)==0);
    char name[32];
    snprintf(name,sizeof name,"%016llx",static_cast<unsigned long long>(face));
    std::vector<std::string> wrong;
    const auto map=stage::parse_faces("\xef\xbb\xbf; note\n[face "+std::string(name)+"]\nあ = 3\nまばたき = 7, 8 0.5\n笑い = 3 0.2\nう = 200\nbroken\n[mouth]\nい = 1\n",wrong);
    CHECK(map.faces.size()==1 && map.faces.at(face).size()==4 && wrong.size()==4);
    const auto sung=[](const std::string &n) -> std::optional<float> {
        if (n=="あ") return .8f;
        if (n=="笑い") return 1.f;
        return {};
    };
    auto shown=block;
    CHECK(!stage::express(map,face+1,shown,sung,1) && !stage::express(map,face,shown,sung,0));
    // The stronger of two expressions wins a key, silent ones rest, and keys nobody named stay the game's.
    CHECK(stage::express(map,face,shown,sung,1) && std::abs(shown.weights[3]-.8f)<1e-6f && shown.weights[7]==0 && shown.weights[8]==0 && shown.weights[9]==1);
    shown=block;
    stage::express(map,face,shown,sung,.5f);
    CHECK(std::abs(shown.weights[3]-.65f)<1e-6f && std::abs(shown.weights[7]-.125f)<1e-6f);

    // What was guessed about a face, what a tool decides about it, and the file that has the last word.
    {
        const auto made=clear_face();
        stage::FaceBlock other{};
        std::copy(made.shape.places.begin(),made.shape.places.end(),other.places);
        const uint64_t id=stage::face_key(other);
        char key[32];
        snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(id));
        const auto guesses=stage::guess_expressions(made.shape);
        const auto guess=[&](const char *name) {return *std::find_if(guesses.begin(),guesses.end(),[&](const auto &g) {return g.expression==name;});};
        const int open=guess("あ").keys[0].key,shut=guess("まばたき").keys[0].key,smile=guess("笑い").keys[0].key,brow=guess("怒り").keys[0].key;
        CHECK(id && guess("あ").confidence>stage::sureEnough && shut!=smile);
        // Here the motion has expressions.
        auto song=dance;
        song.morphs["ああ"].keys={{0,.6f}};
        song.morphs["瞬き"].keys={{0,1.f}};
        song.morphs["笑い"].keys={{0,.5f}};
        song.morphs["怒り"].keys={{0,.25f}};
        save_vmd(folder/"MMD"/"6 Song"/"motion.vmd",song);
        director.option("faces","on");
        ask("on");
        director.reload();
        CHECK(game.until([&] {return director.library(generation).size()==6;},300));
        begin("6 Song");
        CHECK(director.sings());
        stage::Faces faces;
        const auto say=[&](const std::string &line) {
            const auto words=split(line);
            const auto r=faces.command(words);
            return r.error?std::string("error ")+r.error:r.fields;
        };
        const auto shown=[&] {
            auto b=other;
            b.weights[open]=.1f;
            faces.dispatch(director,b,"the result");
            return std::array{b.weights[open],b.weights[shut],b.weights[smile],b.weights[brow]};
        };
        const auto is=[](const std::array<float,4> &a,std::array<float,4> b) {for (int i=0;i<4;++i) if (std::abs(a[size_t(i)]-b[size_t(i)])>1e-4f) return false;return true;};
        faces.load(folder/"MMD",[](const std::string &s) {lines.push_back(s);std::cout<<s<<"\n";});
        CHECK(faces.frame(director) && is(shown(),{.1f,0,0,0}) && faces.wanted()==0); // whose face it is shows a draw
        uint32_t dancer{};
        for (const auto &c:director.cast().actors()) if (c.dancing) dancer=c.id;
        faces.drawn(director,dancer,"the result");
        CHECK(is(shown(),{.1f,0,0,0}) && faces.wanted()==id);
        CHECK(is(shown(),{.1f,0,0,0}) && faces.wanted()==0); // asked for once
        faces.forget(id);
        shown();
        CHECK(faces.wanted()==id); // and again when it came to nothing
        faces.study(director,id,[&] {return made.shape;});
        CHECK(game.until([&] {faces.frame(director);shown();return say("faces").find("\"guesses\"")!=std::string::npos;},300));
        faces.frame(director);
        // Names that mean the same find their key, and two ways to close the eyes share them.
        CHECK(is(shown(),{.6f,1/1.5f,.5f/1.5f,.25f}));
        CHECK(say("faces").find("{\"expression\":\"あ\",\"confidence\":")!=std::string::npos && say("faces").find("\"used\":true,\"by\":\"guess\",\"keys\":{\""+std::to_string(open)+"\":1}}")!=std::string::npos);
        // A tool takes one out and confirms another.
        const std::string face_name(key);
        CHECK(say("face reject "+face_name+" 笑い").empty() && say("face accept "+face_name+" あ").empty() && say("face accept "+face_name+" 歌")=="error not_found" &&
              say("face accept 12 あ")=="error not_found" && say("face reject "+face_name)=="error malformed" && say("face accept xyz あ")=="error malformed");
        faces.frame(director);
        CHECK(is(shown(),{.6f,1,0,.25f}) && say("faces").find("\"by\":\"rejected\"")!=std::string::npos && say("faces").find("\"by\":\"accepted\"")!=std::string::npos);
        const auto written=[&] {std::ifstream in(folder/"mira-faces.ini",std::ios::binary);return std::string(std::istreambuf_iterator<char>(in),{});};
        CHECK(written().find("[face "+face_name+"]\nあ = "+std::to_string(open)+"\n笑い = off\n")!=std::string::npos);
        // The next session has the decisions, and guesses the rest again.
        stage::Faces later_faces;
        later_faces.load(folder/"MMD",[](const std::string &) {});
        {
            CHECK(later_faces.frame(director));
            auto b=other;
            later_faces.dispatch(director,b,"the result");
            later_faces.drawn(director,dancer,"the result");
            b=other;
            CHECK(later_faces.dispatch(director,b,"the result") && std::abs(b.weights[open]-.6f)<1e-4f && b.weights[shut]==0);
        }
        // By hand counts for more than both, also by another name for the same.
        std::ofstream(folder/"MMD"/"faces.ini")<<"[face "<<face_name<<"]\nああ = 99 0.5\nまばたき = off\n";
        faces.load(folder/"MMD",[](const std::string &) {});
        faces.frame(director);
        {
            const auto now=shown();
            CHECK(std::abs(now[0]-.1f)<1e-4f && now[1]==0 && now[2]==0 && std::abs(now[3]-.25f)<1e-4f);
            auto b=other;
            faces.dispatch(director,b,"the result");
            CHECK(std::abs(b.weights[99]-.3f)<1e-4f && say("faces").find("\"by\":\"file\"")!=std::string::npos);
        }
        CHECK(say("face forget "+face_name).empty() && written().find("[face")==std::string::npos);
        // Without guesses, and for a motion that says nothing, only the file counts.
        director.option("guess_faces","off");
        game.run(3);
        CHECK(shown()[3]==0);
        director.option("guess_faces","on");
        begin("1 Solo");
        CHECK(!director.sings() && shown()[3]==0);
        director.stop();
        game.run(30);
        std::filesystem::remove(folder/"MMD"/"faces.ini");
        // What is not understood is said once.
        faces.load(folder/"MMD",[](const std::string &s) {lines.push_back(s);});
        faces.study(director,77,[]() -> stage::FaceShape {throw std::runtime_error("odd buffers");});
        CHECK(game.until([&] {faces.frame(director);return lines.back()=="Stage: face 000000000000004d is not understood, odd buffers";},300));

        // The form the shader reads them in.
        std::vector<uint16_t> ids{7,7,0,2,1},halves;
        for (int i=0;i<30;++i) halves.push_back(uint16_t(i==12?0x3c00:i==13?0xc000:i==14?0x3800:0)); // 1, -2 and a half
        std::vector<Vec3> spots{{9,9,9},{1,2,3},{4,5,6}};
        stage::FaceSource raw;
        raw.vertices=reinterpret_cast<const uint8_t *>(ids.data());raw.vertexBytes=10;raw.vertexSize=2;
        raw.moves=reinterpret_cast<const uint8_t *>(halves.data());raw.moveBytes=60;
        raw.positions=reinterpret_cast<const uint8_t *>(spots.data());raw.positionBytes=36;raw.positionStride=12;
        for (int i=1;i<128;++i) raw.block.places[i]=3;
        const float start=2;
        std::memcpy(&raw.block.rest[5],&start,4);
        const auto read=stage::decode(raw);
        CHECK(read.vertices==std::vector<uint32_t>({0,2,1}) && read.moves[0].x==1 && read.moves[0].y==-2 && read.moves[0].z==.5f && read.positions.size()==3 && read.positions[2].z==6);
        raw.moveBytes=40;
        bool threw{};
        try {stage::decode(raw);} catch (const std::runtime_error &) {threw=true;}
        CHECK(threw);
    }

    // Settings.
    const auto key=[](std::string_view s) {return s=="F7"?118:s=="F8"?119:0;};
    // Saving replaces only the places and keeps the rest to the letter.
    stage::Places places{};
    places[0]={1,0,-.5f,45};
    places[2]={0,.125f,0,0};
    CHECK(stage::parse_settings(stage::with_places("",places),nullptr).places==places);
    const std::string mine="; mine\n[stage]\n# keys\nplay = F7\n place = 1,1,1,1\nplace4=1,0,0,0\nfolder=Dances";
    const auto saved=stage::with_places(mine,places);
    CHECK(saved=="; mine\n[stage]\n# keys\nplay = F7\nplace=1.000,0.000,-0.500,45.0\nfolder=Dances\nplace2=0.000,0.125,0.000,0.0\n");
    CHECK(stage::with_places(saved,places)==saved && stage::with_places(saved,{})=="; mine\n[stage]\n# keys\nplay = F7\nfolder=Dances\n");
    for (const char *bad:{"place=1,2","place=6,0,0,0","place0=0,0,0,0","place9=0,0,0,0","place=,0,0,0"}) CHECK(!stage::parse_settings("[stage]\n"+std::string(bad)+"\n",key).valid);
    CHECK(stage::parse_settings("[stage]\nplay=F7\npause=F8\ncloth=frozen\nvolume=0.3\n",key).valid);
    CHECK(stage::parse_settings("[stage]\n",key).cloth==rig::Cloth::Swing && stage::parse_settings("[stage]\ncloth=live\n",key).cloth==rig::Cloth::Live);
    CHECK(!stage::parse_settings("[stage]\nplay=F7\npause=F7\n",key).valid && !stage::parse_settings("[stage]\nfolder=..\n",key).valid &&
          !stage::parse_settings("[stage]\nloud=1\n",key).valid && !stage::parse_settings("",key).valid);
    if (failed) return 1;
    std::cout<<"stage checks passed\n";
}
