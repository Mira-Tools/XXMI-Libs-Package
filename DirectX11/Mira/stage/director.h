#pragma once
#include "cast.h"
#include "settings.h"
#include "reply.h"
#include "soundtrack.h"
#include "../motion/clock.h"
#include "../motion/formation.h"
#include "../motion/performance.h"
#include "../motion/puppet.h"
#include "../motion/stage.h"
#include <atomic>
#include <chrono>
#include <optional>
#include <span>

// The library, the clock and who dances what. Knows no graphics API.
namespace mira::stage {
using math::Quat;
using math::Vec3;
// What the cursor of the system points at, in the game's units and axes.
struct Sight {Vec3 origin{},direction{},ahead{};}; // the last two are of unit length, `ahead` is where the camera looks

struct Listed {std::string id,name;uint32_t dancers{};bool camera{},music{};};
struct Status {
    enum Phase : uint8_t {Idle,Loading,Waiting,Playing,Paused} phase{}; // Waiting: for a character that can dance
    int32_t current=-1;      // index into the library
    double time{},length{};
    bool loop{};
    uint32_t dancers{};
    std::string problem;     // why the last request does not play
    Cast::Totals totals{};   // what was watched since the start
};
// The camera of a performance, as data. Nothing here moves the game's camera.
struct View {
    bool playing{};          // a performance has a camera and the settings let it lead
    double time{},length{};
    motion::CameraSample sample{};
    float across=8,up=8,along=8; // centimetres of the world per MMD unit: over the stage, upwards, along the view
    float lift{},widen{};        // centimetres and degrees on top
    // The stage in the world: where the first dancer stood at the start, in the game's units (cm) and axes. Not
    // known until the dancer's placement was read once.
    bool placed{};
    Vec3 origin{},right{1,0,0},above{0,0,1},ahead{0,1,0};
};
struct Eye {Vec3 position{},right{},up{},forward{};float fov{};}; // world space, vertical degrees
// The game camera that shows a view, for a camera that looks along `forward`.
Eye to_world(const View &view);
// The same in metres with X right, Y up and Z ahead, which are Y, Z and X of the world: how Mira/CameraMath.h counts.
math::Pose to_metres(const Eye &eye);

class Director {
public:
    // `folder` holds the settings, the performances and the rigs. `key` turns the name of a key into its virtual key.
    Director(std::filesystem::path folder,std::unique_ptr<Soundtrack> music,int (*key)(std::string_view),
             std::function<void(const std::string &)> log);
    ~Director();
    // Reads the settings and the library again. Drawing thread.
    void reload();
    // False: no hook has anything to do, and tick needs no call. Any thread.
    bool on() const {return switchedOn.load(std::memory_order_relaxed) || posing();}
    // The end of a frame. Drawing thread. `looked` is false when the draws of this frame were not handed over, which
    // is allowed while `idle`.
    void tick(double seconds,bool focused,bool looked=true);
    // Nobody dances, nobody is about to, and no skeleton is being worked out. A look at every fourth frame is enough
    // to know who is there.
    bool idle() const {return !show && !waiting && !people.busy() && !posing();}
    // Keeps the characters on screen in the pose they have, also while the stage is switched off. Drawing thread.
    void hold(bool on) {
        if (on!=poseWanted) log(on?"Stage: everybody on screen stands still":"Stage: everybody goes on");
        poseWanted=on;
        if (on) posed=true;
    }
    // From that request until nothing of it is needed any more. Any thread.
    bool posing() const {return posed.load(std::memory_order_relaxed);}
    Cast &cast() {return people;}
    const Settings &settings() const {return active;}
    std::filesystem::path performances() const;
    // An expression of a dancer's motion now, or nothing when the motion has no such track. `part` numbers the
    // dancers of the performance.
    std::optional<float> morph(size_t part,const std::string &name) const;
    // How far the dance has taken over from the game, 0 to 1.
    float presence() const;
    bool playing() const {return show!=nullptr;}
    // Whether the motion has any expressions.
    bool sings() const {return show && singing;}
    // Does a job where it delays no frame. Ends before this object does.
    void background(std::function<void()> job) {worker.post(std::move(job));}
    // Null without one. The time is the one of the last tick.
    const motion::Performance *performing(double &time) const {time=clock.time;return show.get();}
    // The part a character dances, or nothing.
    std::optional<size_t> part(uint32_t actor) const;

    // Any thread. Each answers at once, the status tells what became of it.
    std::vector<Listed> library(uint32_t &generation) const;
    Status status() const;
    std::vector<Cast::Actor> crowd() const;
    View view() const;
    bool play(uint32_t index);
    bool play(std::string_view id);
    void stop();
    void pause(bool paused);
    void seek(double seconds);
    void loop(bool on);
    bool option(std::string_view name,std::string_view value);
    void lead(uint32_t actor);          // 0 picks by itself, ~0 the next one
    // The words of a request after `motion`. See qaqr/docs/motion.md.
    Reply command(std::span<const std::string> words);
    // Puts the stage, which is 0, or a dancer by number elsewhere. False when that is out of reach.
    bool place(uint32_t who,const motion::Spot &spot);
    // What the key for it does: takes the part of a dancer that `sight` meets, leads it and lets it go. Drawing thread.
    void drag(bool held,bool pressed);

    // Set by who knows the camera: the ray under the cursor while the game shows one. Drawing thread.
    std::function<bool(Sight &)> sight;
private:
    struct Order {
        std::shared_ptr<const motion::Performance> start;
        std::shared_ptr<const motion::Formation> places;
        int32_t index=-1;
        bool stop{};
        std::optional<bool> pause,loop;
        std::optional<double> seek;
        std::optional<uint32_t> lead;
        std::vector<std::pair<std::string,std::string>> options;
    };
    struct Dancer {
        uint32_t actor{};
        size_t part{};
        int number{};               // from 1, as places and contacts count them
        motion::Transform stage{};  // the performance in the character's own space
        // From the lead's space into its own, and where it would dance in the lead's if nobody moved it.
        motion::Transform own{};
        motion::Place base{},now{};
        bool formed{},settled{};
        float entered{};            // who joins late fades in alone
        motion::Arms arms;
        motion::Twists twists;
        std::unique_ptr<motion::Puppet> puppet; // once the mouse took hold of it
    };
    // Who was on stage a moment ago. The same character at another distance is another mesh, and goes on as it was.
    struct Gone {std::shared_ptr<const rig::Rig> shape;float entered{};double when{};};
    // A contact of the performance and the bone it leads to.
    struct Grip {const motion::Contact *contact{};int bone=-1;};
    // The part of a dancer that the mouse holds, and where it took it.
    struct Grab {int number{};motion::Puppet::Part part{};Vec3 at{};};
    std::filesystem::path folder;
    int (*keyOf)(std::string_view);
    std::function<void(const std::string &)> log;
    std::atomic<bool> switchedOn{},scanned{},posed{};
    bool poseWanted{},asleep{};                 // asleep: no draws are handed over
    Worker worker;
    Cast people;

    // Drawing thread only.
    Settings active;
    std::shared_ptr<const motion::Performance> show,waiting;
    std::shared_ptr<const motion::Formation> formation,waitingPlaces;
    int32_t waitingIndex=-1;
    double waited{};
    std::vector<motion::Pose> poses;
    std::vector<Dancer> dancers;
    std::vector<Gone> gone;
    motion::Clock clock;
    std::unique_ptr<Soundtrack> music;
    bool musicAsked{},held{},paused{},ending{},jumped{},deaf{};
    bool singing{};
    bool sounding{};                            // the soundtrack is there to be heard
    double musicWait{},running{},searching{},watched{};
    float weight{},fade{};
    std::string ended,trouble;
    uint32_t chosen{},picked{};                 // who leads, and whom the player picked for it
    std::shared_ptr<const rig::Rig> leading;    // of the first dancer, to know the character again
    uint32_t leadDetail{};
    unsigned keys{};
    bool placed{};
    Vec3 startedAt{};
    float pace=8;                               // centimetres of the stage per MMD unit before the stride
    View shown;
    View floor;                                 // the place and the axes of the stage before anybody moved it
    motion::Place center;                       // the moved stage in the space of the lead, in metres
    Places spots{};
    uint32_t arranged{};
    int selected{};                             // whom the keys move
    std::vector<Grip> grips;
    bool recount{};                             // the dancers are others than the grips were made for
    Grab grab;
    uint32_t published{};

    // Shared under guard.
    mutable std::mutex guard;
    std::vector<motion::Set> sets;
    uint32_t generation{};
    Order order;
    Status state;
    View viewed;
    std::vector<Cast::Actor> seen;
    std::vector<std::string> notes;
    Settings told;                              // `active`, as tools may read it
    Places places{};                            // keys and tools change it, the file keeps it
    bool placesSaved=true;
    std::chrono::steady_clock::time_point placesChanged{};
    std::atomic<uint32_t> ticket{},placeRevision{};

    void scan();
    void obey();
    void shortcuts(bool focused,double seconds);
    void shift(unsigned held,unsigned pressed,float seconds);
    void keep();
    bool begin();
    void recast();
    bool take(uint32_t actor,size_t part,std::string &why);
    void end(const char *why,float seconds);
    void finish(const char *why,bool next=false); // `next`: another performance takes over at once
    void adopt(const Settings &was);
    void ease();
    double offset() const {return show->set.audioOffset+active.audioOffset*.001;} // of the music against the motion
    void advance(double seconds);
    void arrange(float seconds);
    void take_contacts();
    void hold();
    void give_way(float seconds);
    Dancer *by_number(int number);
    int free_number() const;
    double listen(double &seconds);
    void hush();
    void cue();
    void publish();
    void problem(std::string text);
    void stand(const Cast::Actor &lead);
};
}
