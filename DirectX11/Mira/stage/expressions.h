#pragma once
#include "../motion/vector_math.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Finds out which shape keys of a face show which expressions of a motion. The game's faces have up to 127 keys a batch
// and no names for them, but what a key does to the vertices tells a closed eye from an open mouth. The idea of a table
// of expressions with replacements follows src/motion/expression.* of Mira-Tools/EFMR (MIT, see motion/LICENSE).
namespace mira::stage {
using math::Vec3;
// What the keys do, as the shader that adds them up reads it.
struct FaceShape {
    std::array<uint32_t,128> places{};   // the first entry of each key, as in the block of constants
    std::vector<uint32_t> vertices;      // per entry, which vertex moves
    std::vector<Vec3> moves;             // and how far at full weight, in centimetres
    std::vector<Vec3> positions;         // of all vertices, in the reference pose
    Vec3 right{1,0,0},front{0,1,0};      // of the character, up is Z
    Vec3 head{};                         // the joint of the head
};
struct Guess {
    std::string expression;              // as in MikuMikuDance
    enum Side : uint8_t {Both,Left,Right};
    struct Key {uint8_t key{};float weight=1;Side side{};};
    std::vector<Key> keys;               // one for both sides, or one a side
    float confidence{};                  // 0 to 1
};
inline constexpr float sureEnough=.55f;  // below that a guess is only told
// The best guess for every expression that has one, in the order of `expressions`.
std::vector<Guess> guess_expressions(const FaceShape &shape);
// Expressions that share the lids of an eye or the lips together never exceed the full weight.
enum class Exclusive : uint8_t {None,Lids,Lips};
Exclusive exclusive(std::string_view name);
// Names that motions use for the same expression, the first one being that of a Guess. Empty for an unknown one.
std::span<const std::string_view> same_expression(std::string_view name);
}
