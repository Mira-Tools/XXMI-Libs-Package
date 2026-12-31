#pragma once
// Sound files, decoded by Windows into 48 kHz 16 bit samples, whole or piece by piece.
#include "AudioMixer.h"
#include "MediaFoundation.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Mira {
constexpr double max_clip_seconds = 120;

// Reads any format Media Foundation knows, the sound of a video included. One thread.
class AudioReader {
	ComPtr<IMFSourceReader> reader;
public:
	uint32_t channels = 2; // mono stays mono
	double seconds = 0;    // 0 when the file does not say
	explicit AudioReader(const std::wstring &path); // throws std::runtime_error
	void Seek(double to) { MediaSeek(reader.Get(), to); }
	// Appends the next samples. False at the end. `at` is the time of the first one,
	// which can lie before a time just sought.
	bool Read(std::vector<int16_t> &samples, double &at);
};

// A whole sound in memory, shared by every voice that plays it.
class AudioClip final : public AudioSource {
	std::vector<int16_t> samples;
	uint32_t channels;
	int64_t frames;
public:
	AudioClip(std::vector<int16_t> &&samples, uint32_t channels);
	uint32_t Fetch(int64_t first, uint32_t count, bool loop, float *out) override;
	int64_t Length() const override { return frames; }
	size_t Bytes() const { return samples.capacity() * sizeof(int16_t); }
};

// Null when the sound is longer than a clip may be. Calls `between` about every second of sound.
std::shared_ptr<AudioClip> DecodeClip(const std::wstring &path, double *seconds, const std::function<void()> &between = {});

// One playing of a long sound. Fill() runs on the decoding thread, the rest on the audio thread.
class AudioStream final : public AudioSource {
	static constexpr int64_t capacity = 1 << 15; // frames, two thirds of a second
	std::vector<int16_t> ring;
	std::atomic<int64_t> filled{}, used{}, length{-1};
	std::unique_ptr<AudioReader> reader;
	std::vector<int16_t> block;
	size_t block_used = 0;
	double from;
	const float following;
	const uint64_t created = GetTickCount64();
	bool failed = false, skipping = true;
public:
	const std::wstring path;
	std::atomic<bool> loop;
	std::atomic<double> origin; // seconds in front of the first frame
	// following is the speed at which the place to start from moves on until the file is open.
	AudioStream(std::wstring path, double from, bool loop, float following = 0);
	// Tops up the ring. False when nothing is left to decode.
	bool Fill();
	uint32_t Fetch(int64_t first, uint32_t count, bool loop, float *out) override;
	int64_t Length() const override { return length.load(std::memory_order_acquire); }
	void Release(int64_t before) override;
};
}
