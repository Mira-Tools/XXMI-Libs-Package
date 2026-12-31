#pragma once
// Shared by the sound and video tests: files made on the spot, and what the process holds.
#include "../../DirectX11/Mira/MediaFoundation.h"
#include <codecapi.h>
#include <tlhelp32.h>
#include <wmcodecdsp.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "user32.lib")

using Mira::ComPtr;
inline int failures = 0;
#define CHECK(condition, ...) do { if (!(condition)) { \
	++failures; printf("FAIL line %d: %s  ", __LINE__, #condition); printf("" __VA_ARGS__); printf("\n"); } } while (0)

struct Folder {
	const std::filesystem::path path = std::filesystem::temp_directory_path() / ("mira-media-" + std::to_string(GetCurrentProcessId()));
	Folder() { std::filesystem::create_directories(path); }
	~Folder() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
	std::wstring operator/(const wchar_t *name) const { return (path / name).wstring(); }
};

inline unsigned Threads()
{
	const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	THREADENTRY32 entry{sizeof(entry)};
	unsigned count = 0;
	for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
		count += entry.th32OwnerProcessID == GetCurrentProcessId();
	CloseHandle(all);
	return count;
}
inline unsigned Handles()
{
	DWORD count = 0;
	GetProcessHandleCount(GetCurrentProcess(), &count);
	return count;
}
// Polls until it is true or the time is up.
inline bool Until(int milliseconds, const std::function<bool()> &true_yet)
{
	for (const auto end = GetTickCount64() + milliseconds; !true_yet(); Sleep(2))
		if (GetTickCount64() > end)
			return false;
	return true;
}

constexpr double pi = 3.14159265358979323846;
using Wave = std::function<double(double seconds, int channel)>;
inline Wave Sine(double hertz, double amplitude = .5)
{
	return [=](double t, int) { return amplitude * std::sin(2 * pi * hertz * t); };
}

// tag 1 is PCM, 3 is float
inline void WriteWav(const std::wstring &path, int tag, int bits, int channels, int rate, double seconds, const Wave &wave, bool extensible = false)
{
	std::vector<uint8_t> data;
	const auto put = [&](const void *value, size_t size) { data.insert(data.end(), static_cast<const uint8_t *>(value), static_cast<const uint8_t *>(value) + size); };
	for (int i = 0; i < int(seconds * rate + .5); ++i)
		for (int c = 0; c < channels; ++c) {
			const double v = wave(double(i) / rate, c);
			if (tag == 3) { const float f = float(v); put(&f, 4); }
			else if (bits == 8) { const uint8_t b = uint8_t(std::lround(v * 127) + 128); put(&b, 1); }
			else { const int32_t n = int32_t(std::llround(v * (double(1ll << (bits - 1)) - 1))); put(&n, bits / 8); }
		}
	WAVEFORMATEXTENSIBLE format{};
	format.Format = {WORD(extensible ? WAVE_FORMAT_EXTENSIBLE : tag), WORD(channels), DWORD(rate), DWORD(rate * channels * bits / 8), WORD(channels * bits / 8), WORD(bits), WORD(extensible ? 22 : 0)};
	format.Samples.wValidBitsPerSample = WORD(bits);
	format.dwChannelMask = channels == 1 ? 4 : 3;
	format.SubFormat = tag == 3 ? MFAudioFormat_Float : MFAudioFormat_PCM;
	const uint32_t head = extensible ? 40 : 18, size = uint32_t(data.size()), riff = 4 + 8 + head + 8 + size;
	std::ofstream file(path, std::ios::binary);
	const auto out = [&](const void *value, size_t count) { file.write(static_cast<const char *>(value), std::streamsize(count)); };
	out("RIFF", 4); out(&riff, 4); out("WAVEfmt ", 8); out(&head, 4); out(&format, head); out("data", 4); out(&size, 4); out(data.data(), size);
}

// Encodes the wave with the first encoder Windows has for the format. False when there is none.
inline bool WriteEncoded(const std::wstring &path, const GUID &subtype, int channels, int rate, double seconds, const Wave &wave)
{
	try {
		ComPtr<IMFSinkWriter> writer;
		ComPtr<IMFMediaType> input, output;
		ComPtr<IMFCollection> offered;
		DWORD stream = 0, count = 0;
		if (FAILED(MFTranscodeGetAudioOutputAvailableTypes(subtype, MFT_ENUM_FLAG_ALL, nullptr, &offered)))
			return false;
		offered->GetElementCount(&count);
		UINT32 best = 0;
		for (DWORD i = 0; i < count; ++i) {
			ComPtr<IUnknown> unknown;
			ComPtr<IMFMediaType> type;
			UINT32 c = 0, r = 0, bytes = 0;
			offered->GetElement(i, &unknown);
			unknown.As(&type);
			type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
			type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
			type->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &bytes);
			UINT32 bits = 16, payload = 0;
			type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
			type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &payload);
			// An MP4 file takes the bare packets, an AAC file the ones with headers.
			if (bits != 16 || (subtype == MFAudioFormat_AAC && payload != UINT32(path.ends_with(L".aac"))))
				continue;
			if (int(c) == channels && int(r) == rate && bytes >= best)
				best = bytes, output = type;
		}
		if (!output)
			return false;
		Mira::CheckMedia(MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer), "writer");
		Mira::CheckMedia(writer->AddStream(output.Get(), &stream), "stream");
		Mira::CheckMedia(MFCreateMediaType(&input), "type");
		input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
		input->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
		input->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(channels));
		input->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(rate));
		input->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
		input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, UINT32(channels * 2));
		input->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, UINT32(rate * channels * 2));
		Mira::CheckMedia(writer->SetInputMediaType(stream, input.Get(), nullptr), "input");
		Mira::CheckMedia(writer->BeginWriting(), "begin");
		for (int done = 0, total = int(seconds * rate); done < total;) {
			const int some = std::min(rate / 10, total - done);
			ComPtr<IMFMediaBuffer> buffer;
			ComPtr<IMFSample> sample;
			BYTE *data = nullptr;
			const DWORD size = DWORD(some * channels * 2);
			MFCreateMemoryBuffer(size, &buffer);
			buffer->Lock(&data, nullptr, nullptr);
			for (int i = 0; i < some * channels; ++i)
				reinterpret_cast<int16_t *>(data)[i] = int16_t(std::lround(wave(double(done + i / channels) / rate, i % channels) * 32767));
			buffer->Unlock();
			buffer->SetCurrentLength(size);
			MFCreateSample(&sample);
			sample->AddBuffer(buffer.Get());
			sample->SetSampleTime(LONGLONG(done * 1e7 / rate));
			sample->SetSampleDuration(LONGLONG(some * 1e7 / rate));
			Mira::CheckMedia(writer->WriteSample(stream, sample.Get()), "write");
			done += some;
		}
		Mira::CheckMedia(writer->Finalize(), "finalize");
		return true;
	} catch (const std::exception &e) {
		printf("  not encoded: %s\n", e.what());
		return false;
	}
}

// Strength of one frequency in a channel of interleaved stereo, 1 for a full sine.
inline double Tone(const float *stereo, size_t frames, int channel, double hertz, double rate = 48000)
{
	double re = 0, im = 0;
	for (size_t i = 0; i < frames; ++i) {
		const double window = .5 - .5 * std::cos(2 * pi * double(i) / double(frames));
		re += stereo[i * 2 + size_t(channel)] * window * std::cos(2 * pi * hertz * double(i) / rate);
		im += stereo[i * 2 + size_t(channel)] * window * std::sin(2 * pi * hertz * double(i) / rate);
	}
	return 4 * std::sqrt(re * re + im * im) / double(frames);
}

// Counts what this program's own code asks of the heap and of locks on one thread, by
// replacing the entries of its import table. The static runtime goes through the same table.
struct CallCounter {
	static inline std::atomic<DWORD> thread{};
	static inline std::atomic<unsigned> heap{}, locks{};
	template <auto Counter, class Result, class... Arguments>
	struct Hook {
		static inline Result(WINAPI *original)(Arguments...);
		static Result WINAPI Call(Arguments... arguments)
		{
			if (GetCurrentThreadId() == thread)
				++*Counter;
			return original(arguments...);
		}
		static bool Install(const char *name)
		{
			auto base = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
			const auto headers = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
			const auto &imports = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
			for (auto module = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + imports.VirtualAddress); module->Name; ++module) {
				auto names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + module->OriginalFirstThunk);
				auto calls = reinterpret_cast<IMAGE_THUNK_DATA *>(base + module->FirstThunk);
				for (; names->u1.AddressOfData; ++names, ++calls) {
					if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) ||
						strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name, name))
						continue;
					DWORD old;
					VirtualProtect(&calls->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
					original = reinterpret_cast<Result(WINAPI *)(Arguments...)>(calls->u1.Function);
					calls->u1.Function = reinterpret_cast<ULONG_PTR>(&Call);
					VirtualProtect(&calls->u1.Function, sizeof(void *), old, &old);
					return true;
				}
			}
			return false;
		}
	};
	static bool Install()
	{
		const bool heaps = Hook<&heap, void *, HANDLE, DWORD, SIZE_T>::Install("HeapAlloc") && Hook<&heap, BOOL, HANDLE, DWORD, void *>::Install("HeapFree");
		const bool guards = Hook<&locks, void, SRWLOCK *>::Install("AcquireSRWLockExclusive");
		Hook<&locks, void, CRITICAL_SECTION *>::Install("EnterCriticalSection");
		return heaps && guards;
	}
};
