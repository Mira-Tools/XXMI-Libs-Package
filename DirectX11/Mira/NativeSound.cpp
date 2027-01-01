#include "NativeSound.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace Mira {
namespace {
std::vector<NativeSound *> all;

std::wstring Trim(std::wstring_view s)
{
	const auto first = s.find_first_not_of(L" \t");
	return first == s.npos ? std::wstring() : std::wstring(s.substr(first, s.find_last_not_of(L" \t") - first + 1));
}

std::vector<std::wstring> Split(std::wstring_view s)
{
	std::vector<std::wstring> out;
	for (;;) {
		const auto comma = s.find(L',');
		out.push_back(Trim(s.substr(0, comma)));
		if (comma == s.npos)
			return out;
		s.remove_prefix(comma + 1);
	}
}

bool Number(const std::wstring &text, double low, double high, double &out)
{
	wchar_t *end = nullptr;
	const double value = std::wcstod(text.c_str(), &end);
	if (text.empty() || *end || !(value >= low && value <= high))
		return false;
	out = value;
	return true;
}

bool Flag(const std::wstring &text, bool &out)
{
	const bool yes = !_wcsicmp(text.c_str(), L"on") || !_wcsicmp(text.c_str(), L"true") || text == L"1";
	if (!yes && _wcsicmp(text.c_str(), L"off") && _wcsicmp(text.c_str(), L"false") && text != L"0")
		return false;
	out = yes;
	return true;
}
}

NativeSound::NativeSound() : dice(unsigned(GetTickCount64() ^ uintptr_t(this) >> 4))
{
	all.push_back(this);
}

NativeSound::~NativeSound() { std::erase(all, this); }

std::shared_ptr<NativeSound> NativeSound::Parse(std::span<const Line> lines,
	const std::function<std::wstring(const std::wstring &)> &path, std::string &error, std::string &note)
{
	std::shared_ptr<NativeSound> made(new NativeSound);
	NativeSound &s = *made;
	std::vector<std::wstring> files;
	std::vector<std::string> seen;
	SoundOptions options;
	bool spatial = false, music = false;
	const auto fail = [&](std::string why) { error = std::move(why); return nullptr; };
	for (const auto &[key, text] : lines) {
		const std::wstring value = Trim(text);
		if (value.empty() || std::find(seen.begin(), seen.end(), key) != seen.end())
			return fail("missing or duplicate setting " + key);
		seen.push_back(key);
		bool good = true;
		double number = 0;
		if (key == "file" || key == "files") {
			if (!files.empty())
				return fail("needs either file or files");
			files = key == "file" ? std::vector{value} : Split(value);
			good = files.size() <= 64 && std::none_of(files.begin(), files.end(), [](const auto &f) { return f.empty(); });
		} else if (key == "pick") {
			if (!_wcsicmp(value.c_str(), L"no_repeat")) s.pick = Pick::NoRepeat;
			else if (!_wcsicmp(value.c_str(), L"random")) s.pick = Pick::Random;
			else if (!_wcsicmp(value.c_str(), L"in_order")) s.pick = Pick::InOrder;
			else good = false;
		} else if (key == "bus") {
			music = !_wcsicmp(value.c_str(), L"bgm");
			good = music || !_wcsicmp(value.c_str(), L"sfx") || !_wcsicmp(value.c_str(), L"voice");
		} else if (key == "volume") {
			good = Number(value, 0, 4, number);
			s.volume = float(number);
		} else if (key == "pitch") {
			const auto range = Split(value);
			double high = 0;
			good = range.size() <= 2 && Number(range[0], .25, 4, number) && Number(range.back(), .25, 4, high) && number <= high;
			s.slowest = float(number);
			s.fastest = float(high);
		} else if (key == "loop") {
			good = Flag(value, s.loop);
		} else if (key == "fade") {
			good = Number(value, 0, 60, number);
			s.fade = float(number);
		} else if (key == "cooldown") {
			good = Number(value, 0, 86400, s.cooldown);
		} else if (key == "duck_music") {
			good = Flag(value, options.ducks);
		} else if (key == "spatial") {
			good = Flag(value, spatial);
		} else if (key == "min_distance" || key == "max_distance") {
			good = Number(value, 0, 1e6, number);
		} else if (key != "model" && key != "bone") {
			return fail("unknown setting " + key);
		}
		if (!good)
			return fail("wrong value of " + key);
	}
	if (files.empty())
		return fail("needs file or files");
	if (spatial)
		note = "plays from no place, because positions of the game's objects are not known";
	options.music = music;
	options.loop = s.loop;
	for (const auto &file : files) {
		options.path = path(file);
		s.voices.push_back({std::make_unique<Sound>(options)});
	}
	return made;
}

int NativeSound::Next()
{
	const int count = int(voices.size());
	if (count == 1)
		return 0;
	switch (pick) {
	case Pick::InOrder: return (last + 1) % count;
	case Pick::Random: return std::uniform_int_distribution(0, count - 1)(dice);
	case Pick::NoRepeat: break;
	}
	if (last < 0)
		return std::uniform_int_distribution(0, count - 1)(dice);
	const int other = std::uniform_int_distribution(0, count - 2)(dice);
	return other + (other >= last);
}

void NativeSound::Frame(double now)
{
	const float step = before > 0 ? float(std::clamp(now - before, 0., .25)) / std::max(fade, .001f) : 0;
	before = now;
	const Asked what = std::exchange(asked, Asked::Nothing);
	if (what == Asked::Stop || (what == Asked::Play && loop && now >= ready))
		for (Voice &voice : voices)
			voice.target = 0;
	if (what == Asked::Play && now >= ready) {
		ready = now + cooldown;
		last = Next();
		Voice &voice = voices[size_t(last)];
		// Only a loop fades in. A click or a word has its own beginning.
		voice.level = loop && fade > 0 ? 0.f : 1.f;
		voice.target = 1;
		voice.sound->Play(volume * voice.level, loop, 0, slowest < fastest ? std::uniform_real_distribution<float>(slowest, fastest)(dice) : slowest);
	}
	for (Voice &voice : voices) {
		if (voice.level == voice.target)
			continue;
		voice.level = voice.level < voice.target ? std::min(voice.level + step, voice.target) : std::max(voice.level - step, voice.target);
		if (voice.level <= 0 && voice.target <= 0)
			voice.sound->Stop();
		else
			voice.sound->Gain(volume * voice.level);
	}
}

void NativeSound::FrameAll(double now)
{
	for (NativeSound *sound : all)
		sound->Frame(now);
}

void NativeSound::Problems(const std::function<void(const std::wstring &, const std::string &)> &tell)
{
	for (const NativeSound *native : all)
		for (const Voice &voice : native->voices)
			if (const auto why = voice.sound->Error(); !why.empty())
				tell(voice.sound->defaults.path, why);
}
}
