#pragma once
// Media Foundation, bound by hand: a config without sounds or videos never loads it.
// Based on the EFMR music player (Mira-Tools/EFMR, src/motion/music.cpp, MIT).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace Mira {
using Microsoft::WRL::ComPtr;
constexpr double media_ticks = 1e7; // 100 ns units

struct MediaFoundation {
	decltype(&::MFCreateMediaType) create_type{};
	decltype(&::MFCreateAttributes) create_attributes{};
	decltype(&::MFCreateDXGIDeviceManager) create_device_manager{};
	decltype(&::MFCreateSourceReaderFromURL) open{};

	// Throws std::runtime_error where Windows has no Media Foundation (the N editions).
	static const MediaFoundation &Get();
};

// Throws std::runtime_error with the step and the code.
void CheckMedia(HRESULT result, const char *step);
double MediaLength(IMFSourceReader *reader); // seconds, 0 when the file does not say
void MediaSeek(IMFSourceReader *reader, double seconds);

struct MediaApartment {
	const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	~MediaApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

// Runs body on a thread of its own that nobody waits for: a reload must not stand still for a codec.
// The thread holds this module, so that unloading it cannot pull the code away.
template <class Body>
bool StartMediaThread(Body body)
{
	auto held = std::make_unique<Body>(std::move(body));
	const HANDLE thread = CreateThread(nullptr, 0, [](void *given) -> DWORD {
		HMODULE module = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
			reinterpret_cast<const wchar_t *>(&MediaFoundation::Get), &module);
		{
			const std::unique_ptr<Body> body(static_cast<Body *>(given));
			(*body)();
		}
		FreeLibraryAndExitThread(module, 0);
	}, held.get(), 0, nullptr);
	if (!thread)
		return false;
	held.release();
	CloseHandle(thread);
	return true;
}
}
