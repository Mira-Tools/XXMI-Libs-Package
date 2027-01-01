#pragma once
#include "director.h"
#include <map>

// Lets the expressions of a motion set the shape keys of a face. The game adds shape keys to the vertices in a
// compute shader that reads one block of constants per batch: 128 places in the list of moved vertices, which stay
// the same, and 128 weights, which change. Which key does what differs from face to face and is written nowhere, so
// it takes a file: MMD\faces.ini. See qaqr/docs/motion.md.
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
    struct Use {std::string morph;uint8_t key{};float weight=1;};
    std::map<uint64_t,std::vector<Use>> faces;
};
// [face 0123456789abcdef] sections with lines like: name of the expression = key weight, key weight
FaceMap parse_faces(std::string_view text,std::vector<std::string> &problems);
// Puts the expressions into a block. `weight` fades between the game's face and the motion's. Keys the file does not
// name stay the game's. False when nothing changed.
bool express(const FaceMap &map,uint64_t face,FaceBlock &block,const std::function<std::optional<float>(const std::string &)> &morph,float weight);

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
    // The words after `motion` that begin with faces or face. Any thread.
    static bool mine(std::span<const std::string> words) {return !words.empty() && (words[0]=="faces" || words[0]=="face");}
    Reply command(std::span<const std::string> words);
private:
    FaceMap map;
    bool active{};
    uint32_t now{};
    std::map<const void *,uint32_t> results;    // what the shader writes, by the frame of the last time
    std::map<const void *,size_t> owners;       // the part danced by the one it belongs to
    // Shared with tools.
    std::mutex guard;
    struct Seen {uint32_t frame{};FaceBlock block{};};
    std::map<uint64_t,Seen> seen;
    std::map<std::pair<uint64_t,uint32_t>,float> trials;
    std::atomic<uint32_t> clock{},until{};
};
}
