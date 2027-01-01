#include "PackSwitch.h"

#include "Control.h"

#include "globals.h"
#include "CommandList.h"
#include "ShaderRegex.h"

#include <algorithm>
#include <memory>

namespace Mira::Packs {

Host host;

namespace {

// Stands for commands of Mods that rehearse or leave, and with neither for what
// was taken out of a list that must not look empty.
class Stand final : public CommandListCommand {
public:
	CommandList::Commands commands;
	bool rehearses = false, leaves = false;

	void run(CommandListState *state) override
	{
		if (leaves && host.witness)
			host.witness(state);
		const auto all = [&] {
			for (size_t i = 0; i < commands.size() && !state->aborted; ++i)
				commands[i]->run(state);
		};
		if (rehearses && host.rehearse)
			host.rehearse(state, all);
		else
			all();
	}
};

struct Section {
	TextureOverride *section;
	// What it matches on, while it is switched off:
	FuzzyMatch first_instance;
	bool has_draw_context_match = false, off = false;
};

// A list that commands are taken out of.
struct List {
	CommandList *list;
	CommandList::Commands full; // as it was loaded
	CommandList::Commands last; // as it was left here
	std::vector<uint32_t> packs; // by command
	size_t shown = 0; // commands from `full` that are in the list now. [ShaderRegex] adds more behind them as it meets shaders.
	bool whole = false; // the list of a single Mod that others look at to see whether it is empty
};

struct Override {
	ShaderOverride *section;
	uint32_t pack;
	DepthBufferFilter depth_filter;
	float filter_index, backup_filter_index;
	bool off = false;
};

struct State {
	bool indexed = false, started = false;
	TextureOverrideMap::iterator section;
	CustomResources::iterator resource;
	size_t buckets = 0; // of customResources, which pools add to while the game runs. Another number has made the iterator invalid.
	std::vector<std::vector<Section>> sections; // by pack
	std::vector<std::vector<CustomResource *>> resources;
	std::vector<List> lists;
	std::vector<Override> overrides;
	struct Regex { uint32_t index, pack; bool marks; }; // marks: changes shaders or gives them a filter_index
	std::vector<Regex> regex;
	std::vector<Part> parts;
};
State &s = *new State;
unsigned revision = 0;

// No draw has this instance for its first.
void match_nothing(Section &entry)
{
	auto &section = *entry.section;
	entry.first_instance = section.match_first_instance;
	entry.has_draw_context_match = section.has_draw_context_match;
	entry.off = true;
	FuzzyMatch never;
	never.op = FuzzyMatchOp::EQUAL;
	never.rhs_type1 = FuzzyMatchOperandType::VALUE;
	never.val = UINT_MAX;
	section.match_first_instance = never;
	section.has_draw_context_match = true;
}

void match_again(Section &entry)
{
	entry.section->match_first_instance = entry.first_instance;
	entry.section->has_draw_context_match = entry.has_draw_context_match;
	entry.off = false;
}

void fill(List &entry, std::span<const Part> parts)
{
	auto &commands = entry.list->commands;
	// What was taken out since does not come back, such as the link to a [ShaderRegex]:
	for (const auto &command : entry.last) {
		if (std::find(commands.begin(), commands.end(), command) != commands.end())
			continue;
		--entry.shown;
		if (const auto at = std::find(entry.full.begin(), entry.full.end(), command); at != entry.full.end()) {
			entry.packs.erase(entry.packs.begin() + (at - entry.full.begin()));
			entry.full.erase(at);
		}
	}
	// What was added since:
	CommandList::Commands added(commands.begin() + std::min(entry.shown, commands.size()), commands.end());
	CommandList::Commands out;
	std::shared_ptr<Stand> stand;
	uint32_t stand_pack = NoPack;
	for (size_t i = 0; i < entry.full.size(); ++i) {
		const uint32_t pack = entry.packs[i];
		const Part part = pack < parts.size() ? parts[pack] : Part::On;
		if (part == Part::On || (part == Part::Leaves && !host.witness)) {
			out.push_back(entry.full[i]);
			stand.reset();
			continue;
		}
		if (part == Part::Off)
			continue;
		if (!stand || stand_pack != pack) {
			stand = std::make_shared<Stand>();
			stand->ini_line = entry.full[i]->ini_line;
			stand->script = entry.full[i]->script;
			stand->rehearses = part == Part::Rehearses;
			stand->leaves = part == Part::Leaves;
			stand_pack = pack;
			out.push_back(stand);
		}
		stand->commands.push_back(entry.full[i]);
	}
	if (entry.whole && out.empty() && !entry.full.empty()) {
		out.push_back(std::make_shared<Stand>());
		out.back()->script = entry.full.front()->script;
	}
	entry.shown = out.size();
	entry.last = out;
	out.insert(out.end(), added.begin(), added.end());
	commands = std::move(out);
}

void add_list(const PackFolders &folders, CommandList &list, bool whole = false)
{
	List entry{&list, {}, {}, {}, 0, whole};
	bool any = false;
	for (const auto &command : list.commands) {
		entry.packs.push_back(folders.Of(command->script));
		any |= entry.packs.back() != NoPack;
	}
	if (!any)
		return;
	entry.full = entry.last = list.commands;
	entry.shown = entry.full.size();
	s.lists.push_back(std::move(entry));
}

}

bool Index(const PackFolders &folders, const Control::Share *share)
{
	if (s.indexed)
		return true;
	CriticalSectionGuard(&G->mCriticalSection);
	if (!s.started) {
		s.started = true;
		s.sections.resize(folders.packs.size());
		s.resources.resize(folders.packs.size());
		s.parts.assign(folders.packs.size(), Part::On);
		s.section = G->mTextureOverrideMap.begin();
	}
	const auto add = [&](TextureOverride &section) {
		if (const uint32_t pack = folders.Of(section.command_list.script); pack != NoPack)
			s.sections[pack].push_back({&section});
	};
	for (unsigned n = 0; s.section != G->mTextureOverrideMap.end(); ++s.section) {
		if (share && !(++n & 63) && share->used())
			return false;
		for (TextureOverride &section : s.section->second)
			add(section);
	}
	if (s.buckets != customResources.bucket_count()) {
		s.buckets = customResources.bucket_count();
		s.resource = customResources.begin();
		for (auto &resources : s.resources)
			resources.clear();
	}
	for (unsigned n = 0; s.resource != customResources.end(); ++s.resource) {
		if (share && !(++n & 63) && share->used())
			return false;
		CustomResource &resource = s.resource->second;
		if (resource.pool && resource.pool_index >= 0)
			continue; // the pool has it
		if (const uint32_t pack = folders.Of(resource.script); pack != NoPack)
			s.resources[pack].push_back(&resource);
	}
	// The rest are few, or only looked at:
	for (const auto &fuzzy : G->mFuzzyTextureOverrides)
		add(*fuzzy->texture_override);
	for (auto &[hash, section] : G->mShaderOverrideMap) {
		add_list(folders, section.command_list);
		add_list(folders, section.post_command_list);
		// Several sections can share a hash, and the last one decides about these:
		if (const uint32_t pack = folders.Of(section.command_list.script); pack != NoPack
				&& (section.depth_filter != DepthBufferFilter::NONE || section.backup_filter_index != FLT_MAX))
			s.overrides.push_back({&section, pack, section.depth_filter, section.filter_index, section.backup_filter_index});
	}
	for (uint32_t i = 0; i < shader_regex_group_index.size(); ++i) {
		auto &group = *shader_regex_group_index[i];
		if (const uint32_t pack = folders.Of(group.command_list.script); pack != NoPack) {
			s.regex.push_back({i, pack, !group.patterns.empty() || group.filter_index != FLT_MAX});
			add_list(folders, group.command_list, true);
			add_list(folders, group.post_command_list, true);
		}
	}
	for (CommandList *list : {&G->present_command_list, &G->post_present_command_list, &G->clear_rtv_command_list, &G->post_clear_rtv_command_list,
			&G->clear_dsv_command_list, &G->post_clear_dsv_command_list, &G->clear_uav_uint_command_list, &G->post_clear_uav_uint_command_list,
			&G->clear_uav_float_command_list, &G->post_clear_uav_float_command_list})
		add_list(folders, *list);
	return s.indexed = true;
}

void Apply(const PackFolders &folders, std::span<const Part> parts, HackerDevice *device)
{
	CriticalSectionGuard(&G->mCriticalSection);
	Index(folders, nullptr);
	std::vector<ID3D11Resource *> gone;
	std::vector<uint32_t> shaders;
	const auto changed = [&](uint32_t pack) { return pack < parts.size() && s.parts[pack] != parts[pack]; };
	const auto off = [&](uint32_t pack) { return parts[pack] == Part::Off; };

	for (uint32_t pack = 0; pack < parts.size(); ++pack) {
		if (!changed(pack))
			continue;
		const Part before = s.parts[pack], now = parts[pack];
		const auto wrapped = [](Part part) { return part == Part::Rehearses || (part == Part::Leaves && host.witness); };
		for (Section &entry : s.sections[pack]) {
			if (entry.off != off(pack))
				entry.off ? match_again(entry) : match_nothing(entry);
			for (CommandList *list : {&entry.section->command_list, &entry.section->post_command_list}) {
				if (list->commands.empty())
					continue;
				if (wrapped(before))
					list->commands = CommandList::Commands(static_cast<Stand &>(*list->commands.front()).commands);
				if (wrapped(now)) {
					auto stand = std::make_shared<Stand>();
					stand->ini_line = list->commands.front()->ini_line;
					stand->script = list->commands.front()->script;
					stand->rehearses = now == Part::Rehearses;
					stand->leaves = now == Part::Leaves;
					stand->commands = std::move(list->commands);
					list->commands.assign(1, std::move(stand));
				}
			}
		}
		if (off(pack))
			for (const CustomResource *resource : s.resources[pack]) {
				if (resource->resource)
					gone.push_back(resource->resource);
				if (resource->pool)
					for (const PoolElement &element : resource->pool->Elements())
						if (element.resource && element.resource->resource)
							gone.push_back(element.resource->resource);
			}
	}
	for (Override &entry : s.overrides) {
		if (!changed(entry.pack) || entry.off == off(entry.pack))
			continue;
		entry.off = off(entry.pack);
		auto &section = *entry.section;
		section.depth_filter = entry.off ? DepthBufferFilter::NONE : entry.depth_filter;
		section.filter_index = entry.off ? FLT_MAX : entry.filter_index;
		section.backup_filter_index = entry.off ? FLT_MAX : entry.backup_filter_index;
	}
	// A rehearsal leaves shaders alone: two Mods cannot each have their own of one.
	for (const auto &regex : s.regex)
		if (changed(regex.pack)) {
			const bool now = parts[regex.pack] == Part::Off || parts[regex.pack] == Part::Rehearses;
			if (auto &group = *shader_regex_group_index[regex.index]; group.off != now && regex.marks) {
				group.off = now;
				shaders.push_back(regex.index);
			}
		}
	if (!shaders.empty() && host.shaders)
		host.shaders(shaders);
	for (List &entry : s.lists)
		if (std::any_of(entry.packs.begin(), entry.packs.end(), changed))
			fill(entry, parts);
	s.parts.assign(parts.begin(), parts.end());
	++revision;
	if (!gone.empty() && host.unbind)
		host.unbind(device, gone);
	if (host.settled && std::none_of(parts.begin(), parts.end(), [](Part part) { return part == Part::Rehearses || part == Part::Leaves; }))
		host.settled();
}

void Forget()
{
	s = {};
	++revision;
	rehearsing = false;
}

Part PartOf(uint32_t pack) { return pack < s.parts.size() ? s.parts[pack] : Part::On; }
uint32_t Count() { return uint32_t(s.parts.size()); }
unsigned Revision() { return revision; }

}
