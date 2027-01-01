#include "MatchCommand.h"

#include <cstdio>

namespace Mira::Match {

using namespace Control;

namespace {

constexpr uint32_t Page = 512;

void hash_field(JsonWriter &w, std::string_view name, uint32_t hash)
{
	char text[9];
	snprintf(text, sizeof(text), "%08x", hash);
	w.field(name, text);
}
// Null instead of nothing:
void text_field(JsonWriter &w, std::string_view name, std::string_view text)
{
	w.key(name);
	if (text.empty()) w.null();
	else w.text(text);
}
void doubt_field(JsonWriter &w, Doubt doubt) { text_field(w, "doubt", doubt == Doubt::None ? std::string_view() : doubt_name(doubt)); }
void frame_field(JsonWriter &w, std::string_view name, uint32_t frame)
{
	w.key(name);
	if (frame) w.integer(frame);
	else w.null();
}

// The rest of a reply: as many rows from `offset` on as fit, and where to go on.
template <class Row, class Write>
std::string page(JsonWriter w, std::string_view id, std::string_view name, const std::vector<Row> &rows, uint32_t offset, Write &&write)
{
	constexpr size_t tail = std::string_view("],\"next\":4294967295}").size();
	w.key(name).open('[');
	size_t next = offset;
	for (; next < rows.size() && next - offset < Page; ++next) {
		const auto before = w.mark();
		write(w.open('{'), next, rows[next]);
		w.close('}');
		if (w.size() + tail > MaxReply) {
			if (next == offset)
				return error_reply(id, Error::TooLarge);
			w.rewind(before);
			break;
		}
	}
	w.close(']').key("next");
	if (next == rows.size()) w.null();
	else w.integer(int64_t(next));
	return w.close('}').take();
}

// The pipe makes these two on its own thread:
std::string sections_reply(const std::string &id, uint32_t generation, const Overview &all, uint32_t script, const std::string &path, const std::vector<SectionMatches> &sections, uint32_t offset)
{
	auto w = reply_head(id, true);
	w.field("generation", generation).field("frame", all.frame).field("script", script);
	text_field(w, "path", path);
	return page(std::move(w), id, "sections", sections, offset, [](JsonWriter &to, size_t, const SectionMatches &s) {
		to.field("section", std::string_view(s.section)).field("type", s.mesh ? "mesh" : "texture");
		hash_field(to, "hash", s.hash);
		hash_field(to, "current", s.target ? s.target : s.hash);
		doubt_field(to, s.doubt);
		frame_field(to, "first", s.first_frame);
		frame_field(to, "last", s.last_frame);
	});
}

std::string scripts_reply(const std::string &id, uint32_t generation, const Overview &all, const std::vector<ScriptMatches> &scripts, uint32_t offset)
{
	auto w = reply_head(id, true);
	w.field("generation", generation).field("frame", all.frame);
	const auto counts = [](JsonWriter &to, const ScriptMatches &s) {
		to.field("meshes", s.meshes).field("meshHits", s.mesh_hits).field("remapped", s.remapped).field("suspected", s.suspected)
		  .field("textures", s.textures).field("textureHits", s.texture_hits);
	};
	ScriptMatches sum;
	for (const ScriptMatches &s : scripts) {
		sum.meshes += s.meshes;
		sum.mesh_hits += s.mesh_hits;
		sum.remapped += s.remapped;
		sum.suspected += s.suspected;
		sum.textures += s.textures;
		sum.texture_hits += s.texture_hits;
	}
	w.field("remap", all.remap);
	text_field(w, "disabled", all.disabled ? all.disabled : "");
	counts(w, sum);
	w.key("bones").open('{').field("agree", all.bones.agree).field("compared", all.bones.compared).field("usable", all.bones.usable()).close('}');
	return page(std::move(w), id, "scripts", scripts, offset, [&](JsonWriter &to, size_t index, const ScriptMatches &s) {
		to.field("index", index);
		text_field(to, "path", s.path);
		counts(to, s);
		doubt_field(to, s.doubt);
	});
}

}

std::optional<Reply> matches_reply(const Call &call, Source &source)
{
	// Nothing, forget, <generation> <offset>, or <generation> <script> <offset>:
	uint32_t generation = call.generation, script = 0, offset = 0;
	const auto &args = call.args;
	if (args.size() == 1 && args.front() == "forget") {
		const uint32_t undone = source.forget();
		return reply_head(call.id, true).field("generation", generation).field("undone", undone).close('}').take();
	}
	const bool one = args.size() == 3;
	if (!(args.empty() || ((one || args.size() == 2) && whole(args.front(), generation) && whole(args.back(), offset) && (!one || whole(args[1], script)))))
		return error_reply(call.id, Error::Malformed);
	if (generation != call.generation)
		return error_reply(call.id, Error::Stale);

	if (!call.again)
		source.begin();
	const auto path = one ? source.path(script) : std::nullopt;
	if (one && !path)
		return error_reply(call.id, Error::NotFound);
	const auto sections = one ? source.sections(script) : nullptr;
	const auto scripts = one ? nullptr : source.scripts();
	if (!sections && !scripts)
		return std::nullopt;
	if (offset && offset >= (one ? sections->size() : scripts->size()))
		return error_reply(call.id, Error::Range);

	return std::function([=, id = std::string(call.id), all = source.overview()] {
		return one ? sections_reply(id, generation, all, script, *path, *sections, offset) : scripts_reply(id, generation, all, *scripts, offset);
	});
}

}
