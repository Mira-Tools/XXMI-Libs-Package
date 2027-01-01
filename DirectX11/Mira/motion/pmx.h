// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "skeleton.h"

// The skeleton of a MikuMikuDance model (.pmx). With the model a motion was
// made for, it plays on that model's proportions, inherited rotations and
// IK instead of the usual ones. Nothing but the bones is kept. Engine-free.
namespace mira::motion {
inline constexpr size_t maxPmxBytes=size_t(512)<<20;
// Every bone in the file's order, not settled yet. Throws
// std::runtime_error when the file is malformed.
Skeleton parse_pmx(std::span<const std::byte> bytes);
// The bones a body motion moves and everything they depend on. Hair,
// clothes and their chains would only cost time. Throws
// std::runtime_error when the body lacks a bone.
Skeleton body_of(const Skeleton &model);
// Both, from a file.
Skeleton read_pmx(const std::filesystem::path &path);
}
