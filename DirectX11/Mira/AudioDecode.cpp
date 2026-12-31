#include "AudioDecode.h"
#include <algorithm>
#include <cmath>

namespace Mira {
namespace {
constexpr DWORD sound_stream = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

void ToFloat(const int16_t *from, uint32_t channels, uint32_t count, float *to)
{
	constexpr float scale = 1.f / 32768;
	if (channels == 1)
		for (uint32_t i = 0; i < count; ++i)
			to[i * 2] = to[i * 2 + 1] = from[i] * scale;
	else
		for (uint32_t i = 0; i < count * 2; ++i)
			to[i] = from[i] * scale;
}
}

AudioReader::AudioReader(const std::wstring &path)
{
	const auto &media = MediaFoundation::Get();
	CheckMedia(media.open(path.c_str(), nullptr, &reader), "opening");
	CheckMedia(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE), "selecting the sound");
	CheckMedia(reader->SetStreamSelection(sound_stream, TRUE), "finding a sound");
	ComPtr<IMFMediaType> native, wanted;
	if (SUCCEEDED(reader->GetNativeMediaType(sound_stream, 0, &native))) {
		UINT32 value = 0;
		if (SUCCEEDED(native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &value)) && value == 1)
			channels = 1;
	}
	CheckMedia(media.create_type(&wanted), "describing the sound");
	wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
	wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
	wanted->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
	wanted->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AudioMixer::rate);
	wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
	wanted->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
	wanted->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AudioMixer::rate * channels * 2);
	wanted->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
	CheckMedia(reader->SetCurrentMediaType(sound_stream, nullptr, wanted.Get()), "converting the sound");
	seconds = MediaLength(reader.Get());
}

bool AudioReader::Read(std::vector<int16_t> &samples, double &at)
{
	for (;;) {
		DWORD flags = 0;
		LONGLONG time = 0;
		ComPtr<IMFSample> sample;
		CheckMedia(reader->ReadSample(sound_stream, 0, nullptr, &flags, &time, &sample), "decoding");
		if (flags & MF_SOURCE_READERF_ERROR)
			throw std::runtime_error("decoding failed");
		if (sample) {
			ComPtr<IMFMediaBuffer> buffer;
			BYTE *data = nullptr;
			DWORD size = 0;
			CheckMedia(sample->ConvertToContiguousBuffer(&buffer), "decoding");
			CheckMedia(buffer->Lock(&data, nullptr, &size), "decoding");
			const auto values = reinterpret_cast<const int16_t *>(data);
			const size_t count = size / (2 * channels) * channels;
			if (count)
				samples.insert(samples.end(), values, values + count);
			buffer->Unlock();
			at = double(time) / media_ticks;
			if (count)
				return true;
		}
		if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			return false;
	}
}

AudioClip::AudioClip(std::vector<int16_t> &&samples, uint32_t channels) :
	samples(std::move(samples)), channels(channels), frames(int64_t(this->samples.size() / channels))
{
}

uint32_t AudioClip::Fetch(int64_t first, uint32_t count, bool loop, float *out)
{
	uint32_t done = 0;
	while (done < count) {
		int64_t at = first + done;
		if (loop && frames > 0) {
			at %= frames;
			if (at < 0)
				at += frames;
		}
		uint32_t some = count - done;
		if (at < 0 || at >= frames) {
			if (at < 0)
				some = uint32_t(std::min<int64_t>(some, -at));
			std::fill_n(out + done * 2, some * 2, 0.f);
		} else {
			some = uint32_t(std::min<int64_t>(some, frames - at));
			ToFloat(samples.data() + at * channels, channels, some, out + done * 2);
		}
		done += some;
	}
	return count;
}

std::shared_ptr<AudioClip> DecodeClip(const std::wstring &path, double *seconds, const std::function<void()> &between)
{
	AudioReader reader(path);
	*seconds = reader.seconds;
	if (reader.seconds > max_clip_seconds)
		return nullptr;
	const size_t second = size_t(AudioMixer::rate) * reader.channels, limit = size_t(max_clip_seconds) * second;
	std::vector<int16_t> samples;
	samples.reserve(size_t(reader.seconds * double(second)) + second / 5);
	double at;
	for (size_t next = second; reader.Read(samples, at);) {
		if (samples.size() > limit)
			return nullptr;
		if (samples.size() < next)
			continue;
		next = samples.size() + second;
		if (between)
			between();
	}
	if (samples.empty())
		throw std::runtime_error("the file has no sound in it");
	if (samples.capacity() > samples.size() + samples.size() / 8)
		samples.shrink_to_fit();
	*seconds = double(samples.size()) / double(second);
	return std::make_shared<AudioClip>(std::move(samples), reader.channels);
}

AudioStream::AudioStream(std::wstring path, double from, bool loop, float following) :
	from(from), following(following), path(std::move(path)), loop(loop), origin(from)
{
}

bool AudioStream::Fill()
{
	if (failed || length.load(std::memory_order_relaxed) >= 0)
		return false;
	try {
		if (!reader) {
			ring.resize(size_t(capacity) * 2);
			reader = std::make_unique<AudioReader>(path);
			from += double(GetTickCount64() - created) / 1000 * following;
			if (reader->seconds > 0 && from >= reader->seconds)
				from = loop ? std::fmod(from, reader->seconds) : reader->seconds;
			origin = from;
			if (from > 0)
				reader->Seek(from);
		}
		const uint32_t channels = reader->channels;
		int64_t produced = filled.load(std::memory_order_relaxed);
		for (bool restarted = false;;) {
			if (block_used == block.size()) {
				double at = 0;
				block.clear();
				block_used = 0;
				if (!reader->Read(block, at)) {
					// Two ends in a row: there is nothing to repeat.
					if (!loop || restarted) {
						length.store(produced, std::memory_order_release);
						reader.reset();
						return false;
					}
					restarted = true;
					from = 0;
					skipping = true;
					reader->Seek(0);
					continue;
				}
				restarted = false;
				if (skipping) {
					// Decoders seek to a packet: drop what precedes the time asked for.
					const double early = (from - at) * AudioMixer::rate;
					if (early >= 1)
						block_used = std::min(size_t(early) * channels, block.size());
					skipping = block_used == block.size();
					if (skipping)
						continue;
				}
			}
			const int64_t room = capacity - (produced - used.load(std::memory_order_acquire));
			if (room <= 0)
				return true;
			const int64_t place = produced % capacity;
			const int64_t count = std::min({room, capacity - place, int64_t((block.size() - block_used) / channels)});
			const int16_t *source = block.data() + block_used;
			int16_t *target = ring.data() + place * 2;
			if (channels == 2)
				std::copy_n(source, count * 2, target);
			else
				for (int64_t i = 0; i < count; ++i)
					target[i * 2] = target[i * 2 + 1] = source[i];
			block_used += size_t(count) * channels;
			produced += count;
			filled.store(produced, std::memory_order_release);
		}
	} catch (const std::exception &) {
		failed = true;
		length.store(filled.load(std::memory_order_relaxed), std::memory_order_release);
		reader.reset();
		return false;
	}
}

uint32_t AudioStream::Fetch(int64_t first, uint32_t count, bool, float *out)
{
	const int64_t end = length.load(std::memory_order_acquire);
	const int64_t have = filled.load(std::memory_order_acquire);
	uint32_t done = 0;
	for (; done < count && first + done < 0; ++done)
		out[done * 2] = out[done * 2 + 1] = 0;
	while (done < count && first + done < have) {
		const int64_t place = (first + done) % capacity;
		const uint32_t some = uint32_t(std::min({int64_t(count - done), have - first - done, capacity - place}));
		ToFloat(ring.data() + place * 2, 2, some, out + done * 2);
		done += some;
	}
	if (end >= 0) {
		std::fill(out + done * 2, out + size_t(count) * 2, 0.f);
		done = count;
	}
	return done;
}

void AudioStream::Release(int64_t before)
{
	if (before > used.load(std::memory_order_relaxed))
		used.store(std::min(before, filled.load(std::memory_order_acquire)), std::memory_order_release);
}
}
