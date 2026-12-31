#include "MediaFoundation.h"
#include <algorithm>
#include <cstdio>

#pragma comment(lib, "mfuuid.lib") // identifiers only, no import

namespace Mira {
void CheckMedia(HRESULT result, const char *step)
{
	if (SUCCEEDED(result))
		return;
	char text[128];
	sprintf_s(text, "%s failed: 0x%08lx", step, static_cast<unsigned long>(result));
	throw std::runtime_error(text);
}

const MediaFoundation &MediaFoundation::Get()
{
	// Stays loaded for the process: shutting down can wait on codecs.
	static const MediaFoundation bound = [] {
		MediaFoundation m;
		const HMODULE platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const HMODULE readers = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!platform || !readers)
			throw std::runtime_error("Media Foundation is not installed");
		const auto startup = reinterpret_cast<decltype(&::MFStartup)>(GetProcAddress(platform, "MFStartup"));
		m.create_type = reinterpret_cast<decltype(m.create_type)>(GetProcAddress(platform, "MFCreateMediaType"));
		m.create_attributes = reinterpret_cast<decltype(m.create_attributes)>(GetProcAddress(platform, "MFCreateAttributes"));
		m.create_device_manager = reinterpret_cast<decltype(m.create_device_manager)>(GetProcAddress(platform, "MFCreateDXGIDeviceManager"));
		m.open = reinterpret_cast<decltype(m.open)>(GetProcAddress(readers, "MFCreateSourceReaderFromURL"));
		if (!startup || !m.create_type || !m.create_attributes || !m.create_device_manager || !m.open)
			throw std::runtime_error("Media Foundation is incomplete");
		CheckMedia(startup(MF_VERSION, MFSTARTUP_LITE), "starting Media Foundation");
		return m;
	}();
	return bound;
}

double MediaLength(IMFSourceReader *reader)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	double seconds = 0;
	if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &value)) && value.vt == VT_UI8)
		seconds = double(value.uhVal.QuadPart) / media_ticks;
	PropVariantClear(&value);
	return seconds;
}

void MediaSeek(IMFSourceReader *reader, double seconds)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	value.vt = VT_I8;
	value.hVal.QuadPart = LONGLONG(std::max(seconds, 0.) * media_ticks);
	CheckMedia(reader->SetCurrentPosition(GUID_NULL, value), "seeking");
}
}
