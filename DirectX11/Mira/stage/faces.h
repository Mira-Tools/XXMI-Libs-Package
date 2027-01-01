#pragma once
#include "director.h"
#include "expressions.h"
#include <array>
#include <map>
#include <set>

// Lets the expressions of a motion set the shape keys of a face. The game adds shape keys to the vertices in a
// compute shader that reads one block of constants per batch: 128 places in the list of moved vertices, which stay
// the same, and 128 weights, which change. Which key does what differs from face to face and is written nowhere. It is
// guessed from what the keys do to the vertices (expressions.h), and MMD\faces.ini has the last word. See
// qaqr/docs/motion.md.
namespace mira::stage {
struct FaceBlock {
    uint32_t places[128];
    float weights[128];
    uint32_t rest[8];
};
static_assert(sizeof(FaceBlock)==66*16);
// Names the face a block belongs to, or 0 when it is something else.
uint64_t face_key(const FaceBlock &block);
// Keys that move any vertex.
uint32_t face_keys(const FaceBlock &block);

struct FaceMap {
    struct Use {std::string morph;uint8_t key{};float weight=1;Exclusive share{};Guess::Side side{};};
    std::map<uint64_t,std::vector<Use>> faces;
    std::map<uint64_t,std::set<std::string>> off; // expressions a face does without, whatever is guessed
};
// [face 0123456789abcdef] sections with lines like: name of the expression = key weight, key weight
// or name = off.
FaceMap parse_faces(std::string_view text,std::vector<std::string> &problems,std::string_view file="faces.ini");
// Puts the expressions into a block. `weight` fades between the game's face and the motion's. Keys the file does not
// name stay the game's. False when nothing changed.
bool express(const FaceMap &map,uint64_t face,FaceBlock &block,const std::function<std::optional<float>(const std::string &)> &morph,float weight);

// The buffers that say what the keys of a face do, as the graphics API reads them.
struct FaceSource {
    const uint8_t *vertices{},*moves{},*positions{};
    size_t vertexBytes{},moveBytes{},positionBytes{};
    uint32_t vertexSize=4,moveSize=2;             // of one number: 2 or 4 bytes, moves are halves or floats
    uint32_t positionStride{},positionOffset{};
    FaceBlock block{};
    Vec3 right{},front{},head{};
};
FaceShape decode(const FaceSource &source);       // throws std::runtime_error

// The shader that adds them up, by the hash of its code.
inline constexpr uint64_t shapeKeyShader=0x9bf4420c82102011;

// All a layer of a graphics API needs. On the drawing thread but for `command`.
class Faces {
public:
    // Reads faces.ini beside the performances.
    void load(const std::filesystem::path &folder,const std::function<void(const std::string &)> &log);
    // Once a frame. Whether the blocks the game fills are worth keeping: only while a performance meets a faces.ini,
    // and for a while after a tool asked.
    bool frame(const Director &director);
    bool watching() const {return active;}
    // At a dispatch of the shader, with the block the game gave it and the identity of the buffer it writes to.
    // Changes the block and returns true when the shader should get another one.
    bool dispatch(const Director &director,FaceBlock &block,const void *result);
    // A dancing character reads this buffer as vertices. Results of the shader tell whose face they belong to.
    void drawn(const Director &director,uint32_t actor,const void *buffer);
    // The face of the last dispatch when its keys are to be guessed and were not yet, else 0. A layer that answers it
    // hands over how to read its buffers, once it also knows which dancer shows the results. `read` runs on the worker.
    uint64_t wanted() const {return wish;}
    void study(Director &director,uint64_t face,std::function<FaceShape()> read);
    void forget(uint64_t face);                   // it could not be read this time
    // The words after `motion` that begin with faces or face. Any thread.
    static bool mine(std::span<const std::string> words) {return !words.empty() && (words[0]=="faces" || words[0]=="face");}
    Reply command(std::span<const std::string> words);
private:
    FaceMap map,used;                           // written by hand, and with everything else that counts
    bool active{};
    uint64_t wish{};
    std::map<uint64_t,int> asked;               // how often
    std::filesystem::path decisions;
    std::function<void(const std::string &)> log;
    uint32_t now{};
    std::map<const void *,uint32_t> results;    // what the shader writes, by the frame of the last time
    std::map<const void *,size_t> owners;       // the part danced by the one it belongs to
    // While everybody stands still: the weights a face had, by what the shader writes and the batch.
    bool held{};
    std::map<std::pair<const void *,uint64_t>,std::array<float,128>> kept;
    // Shared with tools.
    std::mutex guard;
    struct Seen {uint32_t frame{};FaceBlock block{};};
    std::map<uint64_t,Seen> seen;
    std::map<std::pair<uint64_t,uint32_t>,float> trials;
    struct Known {std::vector<Guess> guesses;std::string problem;bool told{};};
    std::map<uint64_t,Known> known;
    FaceMap decided;                            // by a tool
    std::atomic<bool> news{};
    void merge();
    std::string told(uint64_t face) const;
    Reply decide(std::span<const std::string> words);
    std::atomic<uint32_t> clock{},until{};
};
}
