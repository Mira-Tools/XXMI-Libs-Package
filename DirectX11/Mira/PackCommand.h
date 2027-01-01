#pragma once

// The form of the `pack` command and its replies, as in EFMR,
// src/control/protocol.cpp (MIT License, Copyright (c) 2026 QAQ-Revival).

#include "ControlProtocol.h"
#include "Packs.h"

namespace Mira::Control {

struct PackRequest {
	enum Kind : uint8_t { List, Switch, Keys } kind = List;
	uint32_t generation{};
	std::vector<uint32_t> on, off;
	bool force{}; // also what others need
};
// Nothing for a request that is malformed. `args` are the words after `pack`.
std::optional<PackRequest> parse_pack(std::span<const std::string> args);

struct PackRow {
	std::string path;
	bool enabled{}, keys{};
	uint32_t scripts{}, bindings{};
	std::vector<uint32_t> required_by;
};
std::string packs_reply(std::string_view id, uint32_t generation, std::span<const PackRow> rows);
std::string required_reply(std::string_view id, std::span<const std::string> paths, std::span<const PackNeed *const> blocking);

// A list of indices, several joined by commas, where `3-7` stands for all from 3 through 7. Each at most once.
bool parse_indices(std::string_view text, std::vector<uint32_t> &out);

}
