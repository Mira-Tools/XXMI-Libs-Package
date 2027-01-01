#include "MediaVideo.h"
#include "MediaGpu.h"
#include <strmif.h>
#include <codecapi.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <emmintrin.h>
#include <mutex>
#include <vector>

namespace Mira {
namespace {
constexpr DWORD picture_stream = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

// How the decoder lays out its pictures.
struct Layout {
	uint32_t width{}, height{};       // of the buffer
	RECT visible{};
	int32_t stride{};                 // of the first row, negative when it is the bottom one
	double frame = 1. / 30;           // seconds, for pictures that do not say
	bool nv12{}, rgb{};
	VideoColor color;
};

struct Lines { // one picture in the decoder's memory
	ComPtr<IMFMediaBuffer> buffer;
	ComPtr<IMF2DBuffer> flat;
	BYTE *data{};
	LONG pitch{};
	Lines(IMFSample *sample, const Layout &layout)
	{
		CheckMedia(sample->ConvertToContiguousBuffer(&buffer), "reading a picture");
		if (SUCCEEDED(buffer.As(&flat))) {
			CheckMedia(flat->Lock2D(&data, &pitch), "reading a picture");
			return;
		}
		DWORD size = 0;
		CheckMedia(buffer->Lock(&data, nullptr, &size), "reading a picture");
		pitch = layout.stride;
		if (pitch < 0)
			data += size_t(-pitch) * (layout.height - 1);
		if (size < size_t(std::abs(pitch)) * layout.height * (layout.nv12 ? 3 : 2) / 2) {
			buffer->Unlock();
			throw std::runtime_error("a picture is too small");
		}
	}
	~Lines()
	{
		if (flat)
			flat->Unlock2D();
		else
			buffer->Unlock();
	}
};
}

// Averages whole pixels on the way down and repeats them on the way up.
template <size_t channels>
static void Resize(const uint8_t *from, ptrdiff_t from_pitch, uint32_t w, uint32_t h, uint8_t *to, size_t to_pitch, uint32_t width, uint32_t height)
{
	if (w == width && h == height) {
		for (uint32_t y = 0; y < h; ++y)
			memcpy(to + y * to_pitch, from + ptrdiff_t(y) * from_pitch, size_t(w) * channels);
		return;
	}
	std::vector<uint32_t> sums(size_t(w) * channels);
	for (uint32_t y = 0; y < height; ++y) {
		const uint32_t y0 = uint32_t(uint64_t(y) * h / height), y1 = std::max(y0 + 1, uint32_t(uint64_t(y + 1) * h / height));
		std::fill(sums.begin(), sums.end(), 0);
		for (uint32_t row = y0; row < y1; ++row) {
			const uint8_t *const line = from + ptrdiff_t(row) * from_pitch;
			for (size_t i = 0; i < sums.size(); ++i)
				sums[i] += line[i];
		}
		for (uint32_t x = 0; x < width; ++x) {
			const uint32_t x0 = uint32_t(uint64_t(x) * w / width), x1 = std::max(x0 + 1, uint32_t(uint64_t(x + 1) * w / width));
			const uint32_t count = (y1 - y0) * (x1 - x0);
			for (size_t c = 0; c < channels; ++c) {
				uint32_t sum = count / 2;
				for (uint32_t column = x0; column < x1; ++column)
					sum += sums[column * channels + c];
				to[y * to_pitch + x * channels + c] = uint8_t(sum / count);
			}
		}
	}
}

void Nv12ToBgra(const VideoPicture &p, uint8_t *bgra, uint32_t pitch)
{
	// Everything in 1/16 of a step: (value * 128 * factor) >> 16 with factor = 512 * 16 * the real one.
	const double kr = p.color.bt601 ? .299 : .2126, kb = p.color.bt601 ? .114 : .0722, kg = 1 - kr - kb;
	const double luma = p.color.full_range ? 1 : 255. / 219, chroma = p.color.full_range ? 1 : 255. / 224;
	const auto factor = [](double real) { return short(std::lround(real * 512 * 16)); };
	const int black = p.color.full_range ? 0 : 16;
	// U reaches blue by more than 16 bits hold, so half of it is added twice.
	const short y_all = factor(luma), v_red = factor(chroma * 2 * (1 - kr)), u_blue = factor(chroma * (1 - kb)),
		u_green = factor(chroma * 2 * (1 - kb) * kb / kg), v_green = factor(chroma * 2 * (1 - kr) * kr / kg);
	const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(8), middle = _mm_set1_epi16(128), dark = _mm_set1_epi16(short(black)),
		opaque = _mm_set1_epi8(-1), low = _mm_set1_epi16(255);
	const __m128i fy = _mm_set1_epi16(y_all), frv = _mm_set1_epi16(v_red), fbu = _mm_set1_epi16(u_blue), fgu = _mm_set1_epi16(u_green), fgv = _mm_set1_epi16(v_green);
	const auto scaled = [](__m128i value, __m128i by) { return _mm_mulhi_epi16(_mm_slli_epi16(value, 7), by); };
	for (uint32_t row = 0; row < p.height; ++row) {
		const uint8_t *y = p.rows + size_t(row) * p.pitch, *uv = p.chroma + size_t(row / 2) * p.chroma_pitch;
		uint8_t *out = bgra + size_t(row) * pitch;
		uint32_t x = 0;
		for (; x + 16 <= p.width; x += 16) {
			const __m128i ys = _mm_loadu_si128(reinterpret_cast<const __m128i *>(y + x)), uvs = _mm_loadu_si128(reinterpret_cast<const __m128i *>(uv + x));
			const __m128i u = _mm_sub_epi16(_mm_and_si128(uvs, low), middle), v = _mm_sub_epi16(_mm_srli_epi16(uvs, 8), middle);
			const __m128i red = scaled(v, frv), blue_half = scaled(u, fbu), blue = _mm_add_epi16(blue_half, blue_half);
			const __m128i green = _mm_add_epi16(scaled(u, fgu), scaled(v, fgv));
			const __m128i y0 = _mm_add_epi16(scaled(_mm_sub_epi16(_mm_unpacklo_epi8(ys, zero), dark), fy), half);
			const __m128i y1 = _mm_add_epi16(scaled(_mm_sub_epi16(_mm_unpackhi_epi8(ys, zero), dark), fy), half);
			const auto both = [&](__m128i a, __m128i b) { return _mm_packus_epi16(_mm_srai_epi16(a, 4), _mm_srai_epi16(b, 4)); };
			const __m128i r = both(_mm_add_epi16(y0, _mm_unpacklo_epi16(red, red)), _mm_add_epi16(y1, _mm_unpackhi_epi16(red, red)));
			const __m128i g = both(_mm_sub_epi16(y0, _mm_unpacklo_epi16(green, green)), _mm_sub_epi16(y1, _mm_unpackhi_epi16(green, green)));
			const __m128i b = both(_mm_add_epi16(y0, _mm_unpacklo_epi16(blue, blue)), _mm_add_epi16(y1, _mm_unpackhi_epi16(blue, blue)));
			const __m128i bg0 = _mm_unpacklo_epi8(b, g), bg1 = _mm_unpackhi_epi8(b, g), ra0 = _mm_unpacklo_epi8(r, opaque), ra1 = _mm_unpackhi_epi8(r, opaque);
			const auto to = reinterpret_cast<__m128i *>(out + size_t(x) * 4);
			_mm_storeu_si128(to, _mm_unpacklo_epi16(bg0, ra0));
			_mm_storeu_si128(to + 1, _mm_unpackhi_epi16(bg0, ra0));
			_mm_storeu_si128(to + 2, _mm_unpacklo_epi16(bg1, ra1));
			_mm_storeu_si128(to + 3, _mm_unpackhi_epi16(bg1, ra1));
		}
		for (; x < p.width; ++x) {
			const auto part = [](int value, short by) { return (value * 128 * by) >> 16; };
			const int l = part(y[x] - black, y_all) + 8, u = uv[x & ~1u] - 128, v = uv[x | 1] - 128;
			const auto store = [&](int channel, int value) { out[size_t(x) * 4 + size_t(channel)] = uint8_t(std::clamp(value >> 4, 0, 255)); };
			store(0, l + 2 * part(u, u_blue));
			store(1, l - part(u, u_green) - part(v, v_green));
			store(2, l + part(v, v_red));
			store(3, 255 << 4);
		}
	}
}

// What the decoding thread and the player share. Whoever leaves last destroys it, but the decoder's own
// objects live on the thread's stack and go with it.
struct VideoPlayer::Session {
	enum class State { Free, Filling, Ready, Shown }; // Shown: the render thread or the card is reading it
	struct Slot {
		State state = State::Free;
		double begin{};
		bool shared{};
		SharedPicture remote;
		VideoPicture local;
		std::vector<uint8_t> bytes;
	};
	const VideoOptions options;
	const bool nv12;
	const ComPtr<IDXGIAdapter> adapter;

	std::mutex guard;
	std::condition_variable wake;
	// All of this under guard. Times run on over the end of a looping video, so that pictures keep an order.
	std::array<Slot, 2> slots;
	double wanted{};
	double first{}, last{};  // what has been decoded and not dropped by a seek
	double length{};
	bool showing{};          // there has been a picture since the last seek
	ULONGLONG early_since{}; // it has been one from later than asked for since then
	bool seeking{true}, ended{}, quit{};
	std::string error, description;
	Counts counts;

	Session(const VideoOptions &options, bool nv12, ComPtr<IDXGIAdapter> adapter) :
		options(options), nv12(nv12), adapter(std::move(adapter)) {}

	double Slack() const { return options.loop && length > 0 ? std::min(.25, length / 8) : .25; }
	// The wanted time, moved by whole rounds to where the decoder is.
	double Place() const
	{
		if (!options.loop || length <= 0)
			return std::max(wanted, 0.);
		const double from = first - Slack(), round = std::fmod(wanted - from, length);
		return from + (round < 0 ? round + length : round);
	}
	// The decoder would need too long to get there by going on. A clock that steps back a little is
	// not worth a seek, unless it means it.
	bool Far() const
	{
		const double place = Place();
		const bool behind = place < first - Slack() - 1e-6 || (early_since && GetTickCount64() - early_since > 300);
		if (seeking)
			return behind || (!options.loop && place > last + 5);
		const double ahead = options.loop && length > 0 ? std::min(1., length / 4) : 1;
		return behind || (place > last + ahead && !ended);
	}
	Slot *Find(State state) // the earliest
	{
		Slot *found = nullptr;
		for (Slot &slot : slots)
			if (slot.state == state && (!found || slot.begin < found->begin))
				found = &slot;
		return found;
	}

	// Of the decoding thread alone:
	std::vector<uint8_t> scaled;
	std::shared_ptr<VideoDevice> device;

	void Run();
	void Work(bool card);
	void Deliver(IMFSample *sample, const Layout &layout, std::unique_ptr<VideoGpu> &gpu, double begin, bool arrived);
	ComPtr<IMFSourceReader> Reader(std::unique_ptr<VideoGpu> &gpu, Layout &layout) const;
	static Layout Describe(IMFSourceReader *reader);
	std::pair<uint32_t, uint32_t> Target(const Layout &layout) const;
};

std::pair<uint32_t, uint32_t> VideoPlayer::Session::Target(const Layout &layout) const
{
	const double w = layout.visible.right - layout.visible.left, h = layout.visible.bottom - layout.visible.top;
	double width = options.width, height = options.height;
	if (!options.width && !options.height) {
		const double scale = options.longest ? std::min(1., options.longest / std::max(w, h)) : 1;
		width = w * scale;
		height = h * scale;
	} else if (!options.width) {
		width = height * w / h;
	} else if (!options.height) {
		height = width * h / w;
	}
	return {uint32_t(std::clamp(std::lround(width), 1l, 8192l)), uint32_t(std::clamp(std::lround(height), 1l, 8192l))};
}

Layout VideoPlayer::Session::Describe(IMFSourceReader *reader)
{
	ComPtr<IMFMediaType> type;
	Layout layout;
	GUID format{};
	UINT32 numerator = 0, denominator = 0, value = 0;
	CheckMedia(reader->GetCurrentMediaType(picture_stream, &type), "describing the picture");
	CheckMedia(type->GetGUID(MF_MT_SUBTYPE, &format), "describing the picture");
	CheckMedia(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &layout.width, &layout.height), "describing the picture");
	if (!layout.width || !layout.height || layout.width > 8192 || layout.height > 8192)
		throw std::runtime_error("the picture has an impossible size");
	layout.nv12 = format == MFVideoFormat_NV12;
	layout.rgb = format == MFVideoFormat_RGB32 || format == MFVideoFormat_ARGB32;
	layout.visible = {0, 0, LONG(layout.width), LONG(layout.height)};
	MFVideoArea area{};
	if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&area), sizeof(area), nullptr)) &&
		area.Area.cx > 0 && area.Area.cy > 0) {
		const RECT visible{area.OffsetX.value, area.OffsetY.value, area.OffsetX.value + area.Area.cx, area.OffsetY.value + area.Area.cy};
		if (visible.left >= 0 && visible.top >= 0 && visible.right <= layout.visible.right && visible.bottom <= layout.visible.bottom)
			layout.visible = visible;
	}
	if (SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator)) && numerator && denominator)
		layout.frame = double(denominator) / numerator;
	layout.stride = int32_t(MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, layout.nv12 ? layout.width : layout.width * 4));
	layout.color.bt601 = SUCCEEDED(type->GetUINT32(MF_MT_YUV_MATRIX, &value)) && value != MFVideoTransferMatrix_Unknown
		? value == MFVideoTransferMatrix_BT601 : layout.visible.bottom - layout.visible.top < 720;
	layout.color.full_range = SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &value)) && value == MFNominalRange_0_255;
	return layout;
}

// Decoding on the card first, then on the processor, then with Windows converting whatever comes out.
ComPtr<IMFSourceReader> VideoPlayer::Session::Reader(std::unique_ptr<VideoGpu> &gpu, Layout &layout) const
{
	const auto &media = MediaFoundation::Get();
	enum { Card, Processor, Converted };
	for (int way = gpu ? Card : Processor;; ++way) {
		try {
			ComPtr<IMFAttributes> attributes;
			ComPtr<IMFSourceReader> reader;
			ComPtr<IMFMediaType> type;
			CheckMedia(media.create_attributes(&attributes, 1), "opening");
			// Without MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, which would let in decoders of the card's
			// maker that work on their own terms. Those of Windows use the video engine as well.
			if (way == Card)
				attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, gpu->Manager());
			else if (way == Converted)
				attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
			CheckMedia(media.open(options.path.c_str(), attributes.Get(), &reader), "opening");
			CheckMedia(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE), "selecting the picture");
			CheckMedia(reader->SetStreamSelection(picture_stream, TRUE), "finding a picture");
			CheckMedia(media.create_type(&type), "describing the picture");
			type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			type->SetGUID(MF_MT_SUBTYPE, way == Converted ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
			HRESULT chosen = reader->SetCurrentMediaType(picture_stream, nullptr, type.Get());
			if (FAILED(chosen) && way == Card) { // ten bits, which the card converts
				type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
				chosen = reader->SetCurrentMediaType(picture_stream, nullptr, type.Get());
			}
			CheckMedia(chosen, "decoding this format");
			layout = Describe(reader.Get());
			if (way != Card) {
				gpu.reset();
				// Left alone it takes a thread for every processor, away from the game.
				ComPtr<ICodecAPI> codec;
				VARIANT threads{};
				threads.vt = VT_I4;
				threads.lVal = 4;
				if (SUCCEEDED(reader->GetServiceForStream(picture_stream, GUID_NULL, IID_PPV_ARGS(&codec))))
					codec->SetValue(&CODECAPI_AVDecNumWorkerThreads, &threads);
			}
			return reader;
		} catch (const std::exception &) {
			if (way == Converted)
				throw;
		}
	}
}

// Called with a slot in Filling, which nobody else touches.
void VideoPlayer::Session::Deliver(IMFSample *sample, const Layout &layout, std::unique_ptr<VideoGpu> &gpu, double begin, bool arrived)
{
	Slot *slot;
	{
		std::lock_guard lock(guard);
		slot = Find(State::Filling);
	}
	const uint32_t place = uint32_t(slot - slots.data());
	const auto [width, height] = Target(layout);
	ComPtr<IMFMediaBuffer> buffer;
	ComPtr<IMFDXGIBuffer> decoded;
	ComPtr<ID3D11Texture2D> texture;
	UINT slice = 0;
	slot->begin = begin;
	slot->shared = gpu && SUCCEEDED(sample->GetBufferByIndex(0, &buffer)) && SUCCEEDED(buffer.As(&decoded)) &&
		SUCCEEDED(decoded->GetResource(IID_PPV_ARGS(&texture))) && SUCCEEDED(decoded->GetSubresourceIndex(&slice));
	if (slot->shared) {
		slot->remote = gpu->Convert(texture.Get(), slice, layout.visible, layout.color, place, width, height);
	} else {
		const Lines lines(sample, layout);
		VideoPicture &to = slot->local;
		to = {width, height};
		to.color = layout.color;
		const uint32_t wide = uint32_t(layout.visible.right - layout.visible.left), high = uint32_t(layout.visible.bottom - layout.visible.top);
		const ptrdiff_t left = layout.visible.left, top = layout.visible.top, pitch = lines.pitch;
		const uint8_t *const rows = lines.data + top * pitch;
		if (layout.nv12) {
			const uint8_t *const chroma = lines.data + pitch * layout.height + top / 2 * pitch + (left & ~ptrdiff_t(1));
			VideoPicture from{width, height, rows + left, uint32_t(pitch), chroma, uint32_t(pitch), layout.color};
			const uint32_t even = (width + 1) & ~1u, half = (height + 1) / 2;
			std::vector<uint8_t> &planes = nv12 ? slot->bytes : scaled;
			if (nv12 || width != wide || height != high) {
				planes.resize(size_t(even) * (height + half));
				Resize<1>(rows + left, pitch, wide, high, planes.data(), even, width, height);
				Resize<2>(chroma, pitch, (wide + 1) / 2, (high + 1) / 2, planes.data() + size_t(even) * height, even, even / 2, half);
				from.rows = planes.data();
				from.chroma = planes.data() + size_t(even) * height;
				from.pitch = from.chroma_pitch = even;
			}
			if (nv12) {
				to = from;
			} else {
				to.pitch = width * 4;
				slot->bytes.resize(size_t(to.pitch) * height);
				Nv12ToBgra(from, slot->bytes.data(), to.pitch);
			}
		} else if (layout.rgb) {
			to.pitch = width * 4;
			slot->bytes.resize(size_t(to.pitch) * height);
			Resize<4>(rows + left * 4, pitch, wide, high, slot->bytes.data(), to.pitch, width, height);
			for (size_t i = 3; i < slot->bytes.size(); i += 4)
				slot->bytes[i] = 255;
		} else {
			throw std::runtime_error("the picture has an unknown layout");
		}
		to.rows = slot->bytes.data();
	}
	std::lock_guard lock(guard);
	// The game may have asked for another place while this was converted.
	slot->state = Far() && !seeking ? State::Free : State::Ready;
	counts.delivered += slot->state == State::Ready;
	counts.hardware = slot->shared;
	// A picture from on the way there only shows that something happens. To count it as arrival would make
	// a slow decoder start over from the same key picture again and again.
	if (arrived)
		seeking = false;
}

void VideoPlayer::Session::Work(bool card)
{
	std::unique_ptr<VideoGpu> gpu;
	if (card)
		try { gpu = std::make_unique<VideoGpu>(device = VideoDevice::Get(adapter.Get())); } catch (const std::exception &) {}
	Layout layout;
	const auto reader = Reader(gpu, layout);
	if (!gpu)
		device.reset();
	double round = 0;   // where this passage through the file begins
	double given = 0;   // when the last picture went out
	bool any = false;   // since the last end or seek
	ComPtr<IMFSample> skipped;
	double skipped_at = 0;
	const auto now = [] { return double(GetTickCount64()) / 1000; };
	{
		const auto [width, height] = Target(layout);
		char text[128];
		sprintf_s(text, "%ux%u, %.3g pictures per second, decoded by the %s", width, height, 1 / layout.frame, gpu ? "card" : "processor");
		std::lock_guard lock(guard);
		length = MediaLength(reader.Get());
		description = text;
		// The first request starts where it points, without a detour through the beginning.
		first = length <= 0 ? 0 : options.loop ? std::fmod(wanted, length) : std::clamp(wanted, 0., length);
		if (first < 0)
			first += length;
		last = first;
	}
	bool moved = first > .1;
	for (;;) {
		double target;
		{
			std::unique_lock lock(guard);
			wake.wait(lock, [&] { return quit || moved || Far() || (Find(State::Free) && !ended); });
			if (quit)
				return;
			target = Place();
			if (moved || Far()) {
				for (Slot &slot : slots)
					if (slot.state == State::Ready)
						slot.state = State::Free;
				double inside = options.loop && length > 0 ? std::fmod(target, length) : length > 0 ? std::min(target, length) : target;
				if (inside < 0)
					inside += length;
				round = target - inside;
				first = last = target = round + inside;
				seeking = true;
				ended = showing = moved = false;
				early_since = 0;
				counts.seeks += 1;
				lock.unlock();
				MediaSeek(reader.Get(), inside);
				skipped.Reset();
				any = false;
				given = now();
				continue;
			}
		}
		DWORD flags = 0;
		LONGLONG stamp = 0, duration = 0;
		ComPtr<IMFSample> sample;
		CheckMedia(reader->ReadSample(picture_stream, 0, nullptr, &flags, &stamp, &sample), "decoding");
		if (flags & MF_SOURCE_READERF_ERROR)
			throw std::runtime_error("decoding failed");
		if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))
			layout = Describe(reader.Get());
		bool deliver = false, arrived = true;
		double begin = skipped_at;
		if (sample) {
			begin = round + double(stamp) / media_ticks;
			const double end = begin + (SUCCEEDED(sample->GetSampleDuration(&duration)) && duration > 0 ? double(duration) / media_ticks : layout.frame);
			any = true;
			std::lock_guard lock(guard);
			++counts.decoded;
			last = end;
			target = Place();
			// Too late to be seen, unless the decoder never catches up.
			arrived = end > target + 1e-4;
			deliver = arrived || now() - given > .25;
			if (!deliver) {
				skipped = sample;
				skipped_at = begin;
				continue;
			}
		} else if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
			std::unique_lock lock(guard);
			if (options.loop) {
				if (!any)
					throw std::runtime_error("the file has no pictures");
				if (length <= 0)
					length = last - round;
				round += length;
				lock.unlock();
				any = false;
				MediaSeek(reader.Get(), 0);
				continue;
			}
			if (!any && !counts.decoded)
				throw std::runtime_error("the file has no pictures");
			ended = true;
			// The last picture stays on show, however late it is.
			if (!skipped)
				continue;
			sample = skipped;
			deliver = true;
		}
		if (!deliver)
			continue;
		{
			std::lock_guard lock(guard);
			Slot *const slot = Find(State::Free);
			if (!slot)
				continue; // cannot be: only this thread fills them
			slot->state = State::Filling;
		}
		skipped.Reset();
		given = now();
		try {
			Deliver(sample.Get(), layout, gpu, begin, arrived);
		} catch (const std::exception &) {
			std::lock_guard lock(guard);
			if (Slot *const slot = Find(State::Filling))
				slot->state = State::Free;
			throw;
		}
	}
}

void VideoPlayer::Session::Run()
{
	const MediaApartment apartment;
	for (bool card = adapter && VideoGpu::Available();; card = false) {
		try {
			Work(card);
			break;
		} catch (const std::exception &e) {
			std::lock_guard lock(guard);
			if (!card) {
				error = e.what();
				break;
			}
			// Whatever the card had against it, the processor may not.
			for (Slot &slot : slots)
				if (slot.state == State::Ready)
					slot.state = State::Free;
			seeking = true;
			ended = showing = false;
			early_since = 0;
		}
	}
	if (device)
		VideoDevice::Leave(std::move(device));
}

VideoPlayer::VideoPlayer(VideoOptions options) : options(std::move(options))
{
}

VideoPlayer::~VideoPlayer()
{
	Close();
}

void VideoPlayer::Close()
{
	if (!session)
		return;
	{
		std::lock_guard lock(session->guard);
		session->quit = true;
		before = {before.decoded + session->counts.decoded, before.delivered + session->counts.delivered,
			before.seeks + session->counts.seeks, session->counts.hardware};
	}
	session->wake.notify_one();
	session.reset();
}

void VideoPlayer::Show(double seconds, VideoSurface &surface)
{
	if (failed)
		return;
	if (!std::isfinite(seconds))
		seconds = 0;
	if (!session) {
		session = std::make_shared<Session>(options, surface.WantsNv12(), options.hardware && share ? surface.Adapter() : nullptr);
		session->wanted = seconds;
		if (!StartMediaThread([held = session] { held->Run(); }))
			failed = true;
		return;
	}
	using State = Session::State;
	Session &s = *session;
	Session::Slot *show = nullptr;
	bool call = false;
	std::unique_lock lock(s.guard);
	for (uint32_t i = 0; i < s.slots.size(); ++i)
		if (s.slots[i].state == State::Shown && surface.Copied(i)) {
			s.slots[i].state = State::Free;
			call = true;
		}
	s.wanted = seconds;
	if (s.Far()) {
		call = true;
	} else {
		const double place = s.Place();
		while (Session::Slot *const next = s.Find(State::Ready)) {
			if (next->begin > place + 1e-4 && (s.showing || show))
				break;
			if (show) { // overtaken before it was seen
				show->state = State::Free;
				call = true;
			}
			show = next;
			show->state = State::Shown;
		}
		if (show) {
			s.showing = true;
			s.first = std::min(show->begin, place);
			s.early_since = 0;
		} else if (s.showing && place < s.first - 1e-3) {
			if (!s.early_since)
				s.early_since = GetTickCount64();
		} else {
			s.early_since = 0;
		}
	}
	lock.unlock();
	if (show) {
		const bool shown = show->shared ? surface.Copy(show->remote) : surface.Upload(show->local);
		if (!shown && show->shared) {
			// The game's device cannot open what the other one made, so start over through memory.
			share = false;
			return Close();
		}
		if (!show->shared) {
			lock.lock();
			show->state = State::Free;
			lock.unlock();
			call = true;
		}
	}
	if (call)
		s.wake.notify_one();
}

double VideoPlayer::Seconds() const
{
	if (!session)
		return 0;
	std::lock_guard lock(session->guard);
	return session->length;
}

std::string VideoPlayer::Error()
{
	if (failed || !session)
		return {};
	std::string error;
	{
		std::lock_guard lock(session->guard);
		error = std::exchange(session->error, {});
	}
	if (!error.empty()) {
		Close();
		failed = true;
	}
	return error;
}

std::string VideoPlayer::Description()
{
	if (!session)
		return {};
	std::lock_guard lock(session->guard);
	return std::exchange(session->description, {});
}

VideoPlayer::Counts VideoPlayer::Count() const
{
	Counts all = before;
	if (session) {
		std::lock_guard lock(session->guard);
		all.decoded += session->counts.decoded;
		all.delivered += session->counts.delivered;
		all.seeks += session->counts.seeks;
		all.hardware = session->counts.hardware;
	}
	return all;
}
}
