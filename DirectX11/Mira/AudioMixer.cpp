#include "AudioMixer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Mira {
namespace {
constexpr auto relaxed = std::memory_order_relaxed;
// A gain moves by its full range in 5 ms, which is what keeps cuts from clicking.
constexpr float slope = 1.f / 240;

float Toward(float value, float target)
{
	return value < target ? std::min(value + slope, target) : std::max(value - slope, target);
}
}

void AudioMixer::Send(uint32_t voice, const AudioOrder &order)
{
	Slot &slot = slots[voice];
	const uint32_t sequence = slot.sequence.load(relaxed);
	slot.sequence.store(sequence + 1);
	slot.source.store(order.source);
	slot.start.store(order.start);
	slot.from.store(order.from);
	slot.gain.store(order.gain);
	slot.speed.store(std::clamp(order.speed, 0.f, max_speed));
	slot.loop.store(order.loop);
	slot.paused.store(order.paused || order.speed <= 0);
	slot.until.store(order.until);
	slot.sequence.store(sequence + 2);
}

AudioMixer::Report AudioMixer::Heard(uint32_t voice) const
{
	const Slot &slot = slots[voice];
	Report report;
	report.start = slot.heard.load();
	report.live = slot.live.load();
	report.at = slot.at.load();
	return report;
}

bool AudioMixer::Holds(const AudioSource *source) const
{
	for (const Slot &slot : slots) {
		const uint32_t moves = slot.moves.load();
		for (const auto &held : slot.held)
			if (held.load() == source)
				return true;
		// One that moved while this looked may have been missed in both places. Asking again later will tell.
		if (moves & 1 || slot.moves.load() != moves)
			return true;
	}
	return false;
}

bool AudioMixer::Waiting() const
{
	for (const Slot &slot : slots)
		if (slot.source.load() && slot.heard.load() != slot.start.load())
			return true;
	return false;
}

// Reads the slot and starts what it asks for. False leaves everything for the next block.
bool AudioMixer::Take(Slot &slot, Voice &voice, AudioOrder &order)
{
	const uint32_t sequence = slot.sequence.load();
	if (sequence & 1)
		return false;
	order.source = slot.source.load();
	order.start = slot.start.load();
	order.from = slot.from.load();
	order.gain = slot.gain.load();
	order.speed = slot.speed.load();
	order.loop = slot.loop.load();
	order.paused = slot.paused.load();
	order.until = slot.until.load();
	if (order.start == voice.start || !order.source)
		return slot.sequence.load() == sequence;

	// The old source stays claimed in one of the two places throughout.
	voice.fading = {};
	slot.moves.fetch_add(1);
	slot.held[1].store(voice.now.source);
	slot.held[0].store(order.source);
	if (slot.sequence.load() != sequence) {
		// Withdrawn in the meantime, so the claim came too late to count.
		slot.held[0].store(voice.now.source);
		slot.held[1].store(nullptr);
		slot.moves.fetch_add(1);
		return false;
	}
	slot.moves.fetch_add(1);
	voice.fading = voice.now;
	voice.start = order.start;
	// A sound that starts at its beginning keeps its attack.
	voice.now = {order.source, order.from, order.from > 0 || order.paused ? 0 : order.gain, order.speed > 0 ? order.speed : 1, order.loop};
	return true;
}

// Adds up to frames of one head to out. False once it has nothing left to play.
bool AudioMixer::Render(Head &head, float target, bool held, float *out, uint32_t frames)
{
	if (held) {
		if (head.gain <= 0)
			return true;
		target = 0;
	}
	float window[(block * uint32_t(max_speed) + 4) * 2];
	uint32_t done = 0;
	if (head.speed == 1) {
		head.at = std::floor(head.at);
		done = head.source->Fetch(int64_t(head.at), frames, head.loop, window);
		for (uint32_t i = 0; i < done; ++i) {
			head.gain = Toward(head.gain, target);
			out[i * 2] += window[i * 2] * head.gain;
			out[i * 2 + 1] += window[i * 2 + 1] * head.gain;
		}
		head.at += done;
	} else {
		const int64_t first = int64_t(std::floor(head.at)) - 1;
		const uint32_t wanted = uint32_t(head.at - std::floor(head.at) + double(frames) * head.speed) + 4;
		const uint32_t got = head.source->Fetch(first, wanted, head.loop, window);
		for (; done < frames; ++done) {
			const double place = head.at - double(first);
			const uint32_t base = uint32_t(place);
			if (base + 2 >= got)
				break;
			const float t = float(place - base);
			head.gain = Toward(head.gain, target);
			for (uint32_t side = 0; side < 2; ++side) {
				// Catmull-Rom through the four neighbours
				const float *p = window + (base - 1) * 2 + side;
				const float a = p[0], b = p[2], c = p[4], d = p[6];
				out[done * 2 + side] += head.gain *
					(b + .5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a))));
			}
			head.at += head.speed;
		}
	}
	const int64_t length = head.source->Length();
	if (head.loop && length > 0 && head.at >= double(length))
		head.at = std::fmod(head.at, double(length));
	head.source->Release(int64_t(head.at) - 1);
	return head.loop || length < 0 || head.at < double(length);
}

bool AudioMixer::Mix(float *out, uint32_t frames, int64_t now)
{
	std::memset(out, 0, size_t(frames) * 2 * sizeof(float));
	bool any = false;
	for (uint32_t done = 0; done < frames; done += block) {
		const uint32_t count = std::min(frames - done, block);
		float *const mixed = scratch.data();
		bool sounding = false;
		for (uint32_t v = 0; v < voices; ++v) {
			Slot &slot = slots[v];
			Voice &voice = playing[v];
			AudioOrder order;
			const bool read = Take(slot, voice, order);
			if (!voice.now.source && !voice.fading.source)
				continue;
			if (!sounding)
				std::memset(mixed, 0, count * 2 * sizeof(float));
			sounding = true;
			if (voice.now.source) {
				Head &head = voice.now;
				float target = head.gain;
				bool ending = false, held = false;
				if (read) {
					ending = !order.source || now > order.until;
					target = ending ? 0 : order.gain;
					held = order.paused;
					if (order.speed > 0)
						head.speed = order.speed;
					head.loop = order.loop;
				}
				if (!Render(head, target, held, mixed, count) || (ending && head.gain <= 0)) {
					head.source = nullptr;
					slot.held[0].store(nullptr);
				}
				slot.at.store(head.at);
			}
			if (voice.fading.source) {
				Head &head = voice.fading;
				if (!Render(head, 0, false, mixed, count) || head.gain <= 0) {
					head.source = nullptr;
					slot.held[1].store(nullptr);
				}
			}
			slot.live.store(voice.now.source != nullptr);
			slot.heard.store(voice.start);
		}
		if (sounding) {
			any = true;
			const float target = volume.load(relaxed);
			if (!sounded)
				level = target;
			for (uint32_t i = 0; i < count; ++i) {
				level = Toward(level, target);
				out[(done + i) * 2] = mixed[i * 2] * level;
				out[(done + i) * 2 + 1] = mixed[i * 2 + 1] * level;
			}
		}
		sounded = sounding;
	}
	return any;
}

void AudioMixer::Drop()
{
	for (uint32_t v = 0; v < voices; ++v) {
		playing[v].now = playing[v].fading = {};
		slots[v].live.store(false);
		for (auto &held : slots[v].held)
			held.store(nullptr);
	}
}
}
