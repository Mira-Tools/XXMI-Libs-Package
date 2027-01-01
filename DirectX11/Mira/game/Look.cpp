#include "Look.h"

#include "../unreal/Bridge.h"

#include <algorithm>
#include <charconv>
#include <cstdio>

namespace Mira::Game {
namespace {

bool Number(std::string_view text, double &out)
{
	const auto read = std::from_chars(text.data(), text.data() + text.size(), out);
	return read.ec == std::errc() && read.ptr == text.data() + text.size() && std::isfinite(out);
}

// Calls `take` for each of the words.
template <class Take> void Each(std::string_view words, Take take)
{
	while (!words.empty()) {
		const size_t end = std::min(words.find(' '), words.size());
		if (end)
			take(words.substr(0, end));
		words.remove_prefix(std::min(end + 1, words.size()));
	}
}

int64_t Ticks()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return now.QuadPart;
}

}

bool Item::Read(std::string_view value)
{
	std::string low(value);
	for (char &c : low)
		if (c >= 'A' && c <= 'Z')
			c += 32;
	if (low == "game") {
		Unset();
		return true;
	}
	bool known = false;
	Each(words, [&](std::string_view one) { known |= one == low; });
	uint32_t rgb = 0;
	double read = 0;
	if (known) {
		word = low;
	} else if (colour && low.size() == 7 && low[0] == '#') {
		const auto hex = std::from_chars(low.data() + 1, low.data() + 7, rgb, 16);
		if (hex.ec != std::errc() || hex.ptr != low.data() + 7)
			return false;
		tint = {float(rgb >> 16) / 255, float(rgb >> 8 & 255) / 255, float(rgb & 255) / 255, 1};
		word.clear();
	} else if (lowest != highest && Number(low, read) && read >= lowest && read <= highest) {
		number = read;
		word.clear();
	} else {
		return false;
	}
	set = true;
	state = State::Waiting;
	return true;
}

std::string Item::Value() const
{
	if (!set)
		return "game";
	if (!word.empty())
		return word;
	char text[32];
	if (colour) {
		const auto byte = [](float v) { return unsigned(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
		std::snprintf(text, sizeof(text), "#%02x%02x%02x", byte(tint.r), byte(tint.g), byte(tint.b));
		return text;
	}
	return {text, std::to_chars(text, text + sizeof(text), number).ptr};
}

Slice::Slice(unsigned microseconds)
{
	static const int64_t frequency = [] {
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		return f.QuadPart;
	}();
	until = Ticks() + frequency * microseconds / 1000000;
}

bool Slice::Used() const { return !endless && Ticks() >= until; }

Item *Look::Find(std::string_view id)
{
	const auto at = std::find_if(items.begin(), items.end(), [&](const Item &item) { return item.id == id; });
	return at == items.end() ? nullptr : &*at;
}

void Look::Plan()
{
	const bool busy = acting || Lingers() || SetMore() || std::any_of(items.begin(), items.end(), [](const Item &item) { return item.set; });
	constexpr uint32_t Soon = 16;
	interval = hurried && (busy || survey > 0) ? Soon : busy ? std::max(Pace(), 1u) : survey > 0 ? 500 : 0;
}

std::string Look::ApplySettings(std::span<const Unreal::FeatureSetting> lines)
{
	const auto before = items;
	const auto more = Keepsake();
	for (Item &item : items)
		item.Unset();
	Reset();
	std::string problem;
	for (const auto &line : lines) {
		Item *const item = Find(line.key);
		if (item ? item->Read(line.value) : ReadMore(line.key, line.value))
			continue;
		problem = "line " + std::to_string(line.line) + ": " + (item ? line.key + " does not take " + line.value : "there is no " + line.key);
		break;
	}
	if (!problem.empty()) {
		items = before;
		if (more)
			Recall(more);
		return problem;
	}
	Changed();
	Plan();
	return {};
}

void Look::Tick(UeEngine &engine, const Unreal::FeatureTick &tick)
{
	if (tick.map_changed) {
		Forget(engine);
		told.clear();
	}
	Scene scene;
	scene.now = tick.now_ms;
	scene.elapsed = last && tick.now_ms > last ? std::min(double(tick.now_ms - last) / 1000, .25) : 0;
	last = tick.now_ms;
	if (void *const controller = engine.PlayerController())
		engine.GetFlag(controller, "bShowMouseCursor", scene.pointer);

	const bool wanted = Lingers() || SetMore() || std::any_of(items.begin(), items.end(), [](const Item &item) { return item.set; });
	if (wanted) {
		acting = true;
		Act(engine, scene);
	} else if (acting) {
		Restore(engine, true);
	}
	acting = wanted;
	if (survey > 0) {
		if (!surveyed && Survey(engine, scene)) {
			surveyed = true;
			survey = std::min(survey, 20);
		}
		std::erase_if(asked, [&](const auto &one) {
			const bool found = engine.Call(engine.DefaultObject(one.first), one.second).Exists();
			Note(one.first + "." + one.second, found);
			return found;
		});
		if (surveyed && asked.empty())
			survey = 0;
		else if (!scene.more)
			--survey;
	}
	hurried = scene.more;
	Plan();
}

void Look::Stop(UeEngine &engine, bool calls)
{
	Restore(engine, calls);
	Forget(engine);
	acting = false;
	last = 0;
}

std::optional<Control::Error> Look::Control(UeEngine &engine, std::span<const std::string> words, JsonWriter &out)
{
	using Control::Error;
	if (words.empty()) {
		out.key("items").open('[');
		for (const Item &item : items) {
			out.open('{').field("id", item.id).field("value", std::string_view(item.Value())).field("state", item.state);
			if (!item.set) {
				const auto usable = Usable(engine, item);
				out.key("usable");
				if (usable) out.boolean(*usable);
				else out.null();
			}
			out.key("words").open('[');
			Each(item.words, [&](std::string_view word) { out.text(word); });
			out.close(']');
			if (item.lowest != item.highest)
				out.key("range").open('[').number(float(item.lowest)).number(float(item.highest)).close(']');
			if (item.colour)
				out.field("colour", true);
			out.close('}');
		}
		out.close(']');
		More(engine, out);
		return Error::None;
	}
	if (words[0] == "set") {
		if (words.size() != 3)
			return Error::Malformed;
		Item *const item = Find(words[1]);
		if (item ? !item->Read(words[2]) : !ReadMore(words[1], words[2]))
			return item ? Error::Range : Error::NotFound;
		Changed();
		Plan();
		return Error::None;
	}
	if (words[0] == "restore") {
		if (words.size() > 2)
			return Error::Malformed;
		Item *const item = words.size() > 1 ? Find(words[1]) : nullptr;
		if (words.size() > 1 && !item)
			return Error::NotFound;
		if (item) {
			item->Unset();
		} else {
			for (Item &one : items)
				one.Unset();
			Reset();
		}
		Changed();
		Plan();
		return Error::None;
	}
	const auto answer = Command(engine, words, out);
	Plan();
	return answer;
}

void Look::NoteFunction(std::string_view cls, std::string_view function)
{
	if (notes.emplace(std::string(cls) + "." + std::string(function), false).second)
		asked.emplace_back(cls, function);
}

void Look::Describe(std::string &out) const
{
	for (const bool found : {true, false}) {
		std::string line;
		for (const auto &[what, there] : notes)
			if (there == found)
				line += (line.empty() ? "" : ", ") + what;
		if (!line.empty())
			out += (found ? "  found: " : "  missing: ") + line + "\n";
	}
	DescribeMore(out);
}

void Look::Tell(UeEngine &engine, const std::string &text)
{
	if (told.size() >= 200 || std::find(told.begin(), told.end(), text) != told.end())
		return;
	told.push_back(text);
	engine.GetBridge().Log("Game " + std::string(name) + ": " + text);
}

}
