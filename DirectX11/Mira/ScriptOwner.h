#pragma once

#include <cstdint>

namespace Mira {

// A script by its place among the loaded ones, in the order of `files`.
constexpr uint32_t NoScript = UINT32_MAX;

// The one whose lines are being parsed, which every command keeps that is made from them. See Scripts::Line().
inline uint32_t parsed_script = NoScript;

}
