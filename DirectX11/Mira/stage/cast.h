#pragma once
#include "../rig/dancer.h"
#include "statue.h"
#include "worker.h"
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// Follows the skinned characters a frame draws, works out their rigs in the background and gives the ones that dance
// new bone tables. Knows nothing of a graphics API: the layer of one hands over identities and memory.
//
// Everything here runs on the thread that draws, except the jobs it gives to the worker.
namespace mira::stage {
inline constexpr size_t tableBones=256,tableFloats=tableBones*12,tableBytes=tableFloats*sizeof(float);

// One draw of a skinned section, as the game asked for it.
struct Draw {
    const void *vertices{},*indices{};       // the buffers of the positions and the indices
    rig::Range range;
    // The constants a vertex shader finds its bones in: [1] is where the current table is bound. [0] holds the
    // table of the last frame, or the current one when [1] is something else.
    const void *slots[2]{};
    const void *object{};                    // the constants that place the object in the world
    // The first four rows of those, where the processor can read them at the draw. They tell characters apart better
    // than anything else, and no placement is asked for afterwards.
    const float *world{};
};
struct Swap {
    const float *rows{};                     // tableFloats of them, valid until the next frame
    uint64_t id{};                           // changes with the contents, 0 to leave the slot alone
    uint32_t bones{};                        // how many of the rows' bones the section can use
};
struct Answer {
    Swap slots[2];
    uint32_t fetch{};                        // the vertices of this mesh are wanted, see geometry
    uint32_t locate{};                       // the placement of this actor is wanted, see place
    uint32_t actor{};                        // who is drawn, when it dances
    uint32_t looked{};                       // bones of the table whose contents were needed, as in the next frame
};
// The buffers of a mesh as the graphics API reads them.
struct Source {
    const uint8_t *positions{},*skin{},*indices{};
    size_t positionBytes{},skinBytes{},indexBytes{};
    uint32_t positionStride{},positionOffset{},skinStride{};
    std::vector<uint32_t> bones,weights;     // offsets of groups of four bytes within a vertex
    bool wide{};                             // 32 bit indices
    bool wideBones{};                        // 16 bit bone numbers
};
rig::Mesh decode(const Source &source);

class Cast {
public:
    // Rigs are kept in `cache`. `log` gets whole lines, on the drawing thread.
    Cast(Worker &worker,std::filesystem::path cache,std::function<void(const std::string &)> log);
    ~Cast();
    Cast(const Cast &)=delete;
    Cast &operator=(const Cast &)=delete;

    // The game is about to write a table. Give it this memory, tableBytes large, and copy it on when it is done.
    float *write(const void *id);
    void written(const void *id);
    // The game put something else there.
    void drop(const void *id) {if (auto *t=find(id)) t->revision=t->resolved=0;}
    bool holds(const void *id) const {return id && find(id)!=nullptr;}
    // Set where nobody sees the game write its tables and reading them is slow. In place of write and written it is
    // then asked for as many bones of a table as are needed, as a rule once a frame, and says whether there are any.
    // Draws come with their `world`, in any order, and a table is another one in every frame.
    std::function<bool(const void *id,float *rows,uint32_t bones)> load;
    // Fills in the buffers when this table drew the same range before in this frame. Asking the graphics API for them
    // costs more than everything else here, and every pass draws the same tables again.
    bool recall(Draw &draw) const;
    // Whether the draw takes other tables than the ones the game bound.
    bool draw(const Draw &draw,Answer &answer);
    // Answers to what a draw asked for. `read` runs on the worker and may throw.
    void geometry(uint32_t mesh,std::function<rig::Mesh()> read);
    std::vector<rig::Range> wanted(uint32_t mesh) const; // the draws of it that count
    void place(uint32_t actor,const float (&world)[16]);
    // The end of a frame. `studies`: skeletons that are not known may be worked out.
    void frame(bool studies=true);
    // After a while without draws and frames: nobody is known to be where they were.
    void wake() {members.clear();++now;}
    // Keeps everybody on screen in the pose of the next frame, and lets them go on.
    void hold(bool on) {statues.want(on);}
    bool holding() const {return statues.holding() || statues.busy();}

    struct Actor {
        uint32_t id{};
        uint64_t rig{};         // the key of its rig, 0 while that is not known
        uint32_t detail{};      // indices drawn
        uint32_t absent{};      // frames since it was last drawn
        float confidence{};
        bool placed{},dancing{};
        float world[16]{};      // rows, the last one is the position
        std::string state;      // what is known about it, for a tool
    };
    // The people on screen, the most detailed first. With `all` also those whose rig is not known.
    std::vector<Actor> actors(bool all=false) const;
    // Asks for the placement of one that does not dance. Dancers are always asked for theirs. 0 ends it.
    void watch(uint32_t actor) {watched=actor;}
    // And for that of everybody.
    void survey(bool on) {surveyed=on;}
    // The placement of one of them. False while it is not known.
    bool where(uint32_t actor,Actor &out) const;
    // Null when the actor is gone or has no rig.
    rig::Dancer *engage(uint32_t actor,const motion::Skeleton &source,std::string &why);
    rig::Dancer *dancer(uint32_t actor);
    void release(uint32_t actor);
    bool seen(uint32_t actor,uint32_t frames) const;
    // The rig an actor would dance on, null while it has none.
    std::shared_ptr<const rig::Rig> shape(uint32_t actor) const;
    bool busy() const {return studying!=0;}   // with a skeleton

    struct Totals {uint64_t tables{},draws{},swaps{};uint32_t meshes{},rigs{},refused{};};
    Totals totals{};
private:
    struct Out {uint32_t pose=~0u;int section=-1;uint64_t revision{},id{};std::unique_ptr<rig::Affine[]> rows;};
    struct Table {
        const void *id{};
        uint64_t revision{};
        uint32_t frame{},order{};           // of the last write
        uint64_t read{};                    // the revision of the rows where they are loaded, and how many
        uint32_t bones{};
        uint64_t resolved{};                // the revision the next four belong to
        uint32_t shown{};                   // the frame that was in
        uint32_t actor{},mesh{};
        rig::Range range;
        std::unique_ptr<rig::Affine[]> rows;
        Out out[2];
    };
    // A table of pointers with linear probing: a draw looks up every slot it finds.
    struct Index {
        std::vector<Table *> cells=std::vector<Table *>(1024);
        size_t used{};
        static size_t mix(const void *p) {return size_t((uintptr_t(p)>>4)*0x9e3779b97f4a7c15>>20);}
        Table *find(const void *id) const {
            const size_t mask=cells.size()-1;
            for (size_t i=mix(id)&mask;;i=(i+1)&mask) {
                if (!cells[i]) return nullptr;
                if (cells[i]->id==id) return cells[i];
            }
        }
        void insert(Table *t);
    };
    struct Model {std::vector<rig::Range> ranges;std::shared_ptr<const rig::Rig> rig;};
    struct Study;
    struct Mesh {
        uint32_t id{};
        const void *vertices{},*indices{};
        struct Seen {rig::Range range;uint32_t frames{},last{};};
        std::vector<Seen> ranges;
        uint32_t last{},window{};
        uint32_t detail{};
        std::vector<Model> models;
        enum class State : uint8_t {Fresh,Asked,Studying,Ready,Refused} state{};
        uint32_t since{};                   // the frame the state began
        std::shared_ptr<Study> study;
        std::vector<rig::Range> wanted;     // the sections under study
        uint32_t tries{};
        std::string why;
        // Whether several sections came with one object in a frame, and until when that is not believed, as one object came
        // with two characters. Together they tell whether another object means another character.
        bool solid{};
        uint32_t loose{};
    };
    struct Member {
        uint32_t id{},mesh{},last{};
        struct Part {rig::Range range;Table *table{},*lastTable{};uint64_t revision{};uint32_t frame{},order{},lastFrame{},lastOrder{};};
        std::vector<Part> parts;
        const void *object{};
        uint32_t objectFrame{},located{};
        bool placed{};
        float world[16]{};
        float step{};                       // how far it came in the last frame, where every draw has its placement
        int model=-1;
        std::unique_ptr<rig::Dancer> dancer;
        uint32_t gathered{};
        uint32_t sampled{};
        uint32_t engaged{};
    };
    struct Result {uint32_t mesh{};std::vector<rig::Range> ranges;std::shared_ptr<const rig::Rig> rig;std::string why;bool more{};size_t frames{};};
    struct Mail {std::mutex guard;std::vector<Result> results;};

    Worker &worker;
    std::filesystem::path cache;
    std::function<void(const std::string &)> log;
    std::shared_ptr<Mail> mail=std::make_shared<Mail>();
    std::vector<std::unique_ptr<Table>> tables,idle; // idle: of addresses that are gone, to be used again
    size_t manyTables=256;
    Index index;
    std::vector<Table *> writes;            // of this frame, in order
    std::unordered_map<uint32_t,std::unique_ptr<Mesh>> meshes;
    std::unordered_map<size_t,uint32_t> meshOf;      // by the addresses of its buffers
    std::vector<std::unique_ptr<Member>> members;
    uint32_t now=1,nextActor=1,nextMesh=1;
    uint64_t revisions{},outputs{};
    uint32_t studying{};                    // one mesh at a time
    uint32_t watched{};
    bool surveyed{};

    Statues statues;

    bool perform(const Draw &draw,Answer &answer);
    bool stand(const Draw &draw,Answer &answer);
    Table *find(const void *id) const {return index.find(id);}
    Table *table(const void *id);
    Table *meet(const void *id);
    bool read(Table &t,uint32_t bones);
    void sweep();
    Mesh *mesh(const void *vertices,const void *indices);
    Mesh *mesh(uint32_t id) const {const auto it=meshes.find(id);return it==meshes.end()?nullptr:it->second.get();}
    static size_t address(const void *vertices,const void *indices) {return Index::mix(vertices)*31+uintptr_t(indices);}
    const Model *model(const Member &a) const;
    Member *member(uint32_t id) const;
    Member &resolve(Table &t,const Table *previous,Mesh &m,const Draw &d,uint32_t &looked);
    Member *nearest(const Table &t,const Mesh &m,const rig::Range &range) const;
    void gather(Member &a,const Table &first,const Model &model);
    void study();
    void sample(Member &a,Mesh &m);
    void deliver();
    static int section(const Model &model,const rig::Range &range);
    static const Model *covers(const Mesh &m,const rig::Range &range);
    int agrees(const Model &model,int s,const Table &t,const Member &a) const;
    static uint32_t bones(const Model &model,int section); // of the table that the section can use
};
}
