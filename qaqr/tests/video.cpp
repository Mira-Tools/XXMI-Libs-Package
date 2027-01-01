// Videos from file to texture: every picture carries its number, so what is on show can be read back.
// Decoding on the processor is tested with WARP, decoding on the card when there is one.
// alone
#include "media.h"
#include "../../DirectX11/Mira/MediaFoundation.cpp"
#include "../../DirectX11/Mira/MediaGpu.cpp"
#include "../../DirectX11/Mira/MediaVideo.cpp"
#include "../../DirectX11/Mira/MediaSurface.cpp"
#include <dxgi1_4.h>
#include <random>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

using namespace Mira;

constexpr int rate = 30, seconds = 3, pictures = rate * seconds;
constexpr uint8_t patches[4][3] = {{200, 40, 40}, {40, 180, 60}, {50, 60, 210}, {128, 128, 128}}; // RGB

// The upper half has the number in eight black or white blocks, the lower four colours. The encoder does
// not write down which matrix they were made with, so it is the one everybody assumes for the size.
static void Draw(std::vector<uint8_t> &nv12, int width, int height, int number)
{
	const double kr = height < 720 ? .299 : .2126, kb = height < 720 ? .114 : .0722;
	nv12.assign(size_t(width) * height * 3 / 2, 128);
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x) {
			uint8_t luma;
			if (y < height / 2) {
				luma = number >> (x * 8 / width) & 1 ? 235 : 16;
			} else {
				const uint8_t *c = patches[x * 4 / width];
				const double l = kr * c[0] + (1 - kr - kb) * c[1] + kb * c[2];
				luma = uint8_t(std::lround(16 + 219. / 255 * l));
				if (!(x & 1) && !(y & 1)) {
					uint8_t *uv = nv12.data() + size_t(width) * height + size_t(y / 2) * width + x;
					uv[0] = uint8_t(std::lround(128 + 224. / 255 * (c[2] - l) / (2 - 2 * kb)));
					uv[1] = uint8_t(std::lround(128 + 224. / 255 * (c[0] - l) / (2 - 2 * kr)));
				}
			}
			nv12[size_t(y) * width + x] = luma;
		}
}

static bool WriteVideo(const std::wstring &path, const GUID &codec, int width, int height, int count = pictures)
{
	try {
		ComPtr<IMFSinkWriter> writer;
		ComPtr<IMFMediaType> input, output;
		DWORD stream = 0;
		CheckMedia(MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer), "writer");
		MFCreateMediaType(&output);
		output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE, UINT32(width), UINT32(height));
		MFSetAttributeRatio(output.Get(), MF_MT_FRAME_RATE, rate, 1);
		MFSetAttributeRatio(output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
		MFCreateMediaType(&input);
		output->CopyAllItems(input.Get());
		input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
		output->SetGUID(MF_MT_SUBTYPE, codec);
		output->SetUINT32(MF_MT_AVG_BITRATE, 6000000);
		output->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, 20);
		CheckMedia(writer->AddStream(output.Get(), &stream), "stream");
		CheckMedia(writer->SetInputMediaType(stream, input.Get(), nullptr), "input");
		CheckMedia(writer->BeginWriting(), "begin");
		std::vector<uint8_t> nv12;
		for (int i = 0; i < count; ++i) {
			Draw(nv12, width, height, i);
			ComPtr<IMFMediaBuffer> buffer;
			ComPtr<IMFSample> sample;
			BYTE *data = nullptr;
			MFCreateMemoryBuffer(DWORD(nv12.size()), &buffer);
			buffer->Lock(&data, nullptr, nullptr);
			memcpy(data, nv12.data(), nv12.size());
			buffer->Unlock();
			buffer->SetCurrentLength(DWORD(nv12.size()));
			MFCreateSample(&sample);
			sample->AddBuffer(buffer.Get());
			sample->SetSampleTime(LONGLONG(i) * 10000000 / rate);
			sample->SetSampleDuration(10000000 / rate);
			CheckMedia(writer->WriteSample(stream, sample.Get()), "write");
		}
		CheckMedia(writer->Finalize(), "finalize");
		return true;
	} catch (const std::exception &e) {
		printf("  not encoded: %s\n", e.what());
		return false;
	}
}

// Reads the number and compares the colours of a BGRA picture.
static int Number(const uint8_t *bgra, uint32_t pitch, uint32_t width, uint32_t height, int *off = nullptr)
{
	const auto at = [&](uint32_t x, uint32_t y) { return bgra + size_t(y) * pitch + size_t(x) * 4; };
	int number = 0;
	for (uint32_t bit = 0; bit < 8; ++bit)
		number |= (at((bit * 2 + 1) * width / 16, height / 4)[1] > 128) << bit;
	if (off) {
		*off = 0;
		for (uint32_t i = 0; i < 4; ++i)
			for (int c = 0; c < 3; ++c)
				*off = std::max(*off, std::abs(at((i * 2 + 1) * width / 8, height * 3 / 4)[2 - c] - patches[i][c]));
	}
	return number;
}

struct MemorySurface final : VideoSurface {
	bool nv12 = false;
	int number = -1, off = 0, uploads = 0;
	uint32_t width = 0, height = 0;
	uint8_t alpha = 0;
	ID3D11Resource *Texture() const override { return nullptr; }
	bool WantsNv12() const override { return nv12; }
	bool Upload(const VideoPicture &p) override
	{
		std::vector<uint8_t> bgra;
		const uint8_t *rows = p.rows;
		uint32_t pitch = p.pitch;
		CHECK(!!p.chroma == nv12);
		if (nv12) {
			bgra.resize(size_t(p.width) * p.height * 4);
			Nv12ToBgra(p, bgra.data(), pitch = p.width * 4);
			rows = bgra.data();
		}
		width = p.width;
		height = p.height;
		alpha = rows[3];
		number = Number(rows, pitch, width, height, &off);
		++uploads;
		return true;
	}
};

struct Card {
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	bool Create(D3D_DRIVER_TYPE type)
	{
		return SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context));
	}
	std::vector<uint8_t> Read(ID3D11Resource *resource, D3D11_TEXTURE2D_DESC *desc, UINT level = 0)
	{
		ComPtr<ID3D11Texture2D> texture, copy;
		resource->QueryInterface(IID_PPV_ARGS(&texture));
		texture->GetDesc(desc);
		D3D11_TEXTURE2D_DESC staging = *desc;
		staging.Width = std::max(1u, desc->Width >> level);
		staging.Height = std::max(1u, desc->Height >> level);
		staging.MipLevels = 1;
		staging.Usage = D3D11_USAGE_STAGING;
		staging.BindFlags = staging.MiscFlags = 0;
		staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		device->CreateTexture2D(&staging, nullptr, &copy);
		context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, resource, level, nullptr);
		D3D11_MAPPED_SUBRESOURCE map{};
		context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map);
		std::vector<uint8_t> out(size_t(staging.Width) * staging.Height * 4);
		for (UINT y = 0; y < staging.Height; ++y)
			memcpy(out.data() + size_t(y) * staging.Width * 4, static_cast<uint8_t *>(map.pData) + size_t(y) * map.RowPitch, size_t(staging.Width) * 4);
		context->Unmap(copy.Get(), 0);
		return out;
	}
	double VideoMemory() // MB of this process on this card
	{
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIAdapter3> adapter3;
		DXGI_QUERY_VIDEO_MEMORY_INFO info{};
		device.As(&dxgi);
		dxgi->GetAdapter(&adapter);
		if (SUCCEEDED(adapter.As(&adapter3)))
			adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
		return double(info.CurrentUsage) / 1048576;
	}
};

static void Conversion()
{
	std::mt19937 random(5);
	for (const bool bt601 : {false, true})
		for (const bool full : {false, true}) {
			constexpr uint32_t w = 70, h = 64; // not a multiple of sixteen
			std::vector<uint8_t> y(w * h), uv(w * h / 2), out(w * h * 4);
			for (auto &v : y) v = uint8_t(random());
			for (auto &v : uv) v = uint8_t(random());
			VideoPicture p{w, h, y.data(), w, uv.data(), w, {bt601, full}};
			Nv12ToBgra(p, out.data(), w * 4);
			const double kr = bt601 ? .299 : .2126, kb = bt601 ? .114 : .0722, kg = 1 - kr - kb;
			int worst = 0, bad = 0;
			for (uint32_t j = 0; j < h; ++j)
				for (uint32_t i = 0; i < w; ++i) {
					const double l = full ? y[j * w + i] / 255. : (y[j * w + i] - 16) / 219., c = full ? 255 : 224;
					const double u = (uv[j / 2 * w + (i & ~1u)] - 128) / c, v = (uv[j / 2 * w + (i | 1)] - 128) / c;
					const double rgb[3] = {l + 2 * (1 - kr) * v, l - 2 * (1 - kb) * kb / kg * u - 2 * (1 - kr) * kr / kg * v, l + 2 * (1 - kb) * u};
					const uint8_t *q = out.data() + (j * w + i) * 4;
					for (int k = 0; k < 3; ++k)
						worst = std::max(worst, std::abs(q[2 - k] - int(std::lround(std::clamp(rgb[k], 0., 1.) * 255))));
					bad += q[3] != 255;
				}
			CHECK(worst <= 1 && !bad, "off by %d, %d pixels see-through", worst, bad);
		}
	std::vector<uint8_t> y(1920 * 1080, 100), uv(1920 * 540, 90), out(1920 * 1080 * 4);
	LARGE_INTEGER a, b, f;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&a);
	for (int i = 0; i < 20; ++i)
		Nv12ToBgra({1920, 1080, y.data(), 1920, uv.data(), 1920, {}}, out.data(), 1920 * 4);
	QueryPerformanceCounter(&b);
	printf("  1080p in %.2f ms\n", double(b.QuadPart - a.QuadPart) / double(f.QuadPart) / 20 * 1000);
}

// Asks for a time until the picture with this number is on show.
template <class Read>
static bool Reaches(VideoPlayer &player, VideoSurface &surface, double time, int number, const Read &read)
{
	const bool there = Until(4000, [&] { player.Show(time, surface); return read() == number; });
	if (!there)
		printf("  at %.3f s: %d instead of %d (%s)\n", time, read(), number, player.Error().c_str());
	return there;
}

static void Playing(const Folder &folder, bool nv12)
{
	const unsigned threads = Threads();
	{
		MemorySurface s;
		s.nv12 = nv12;
		const auto read = [&] { return s.number; };
		VideoPlayer once({folder / L"h264.mp4"});
		CHECK(Threads() == threads);
		CHECK(Reaches(once, s, 0, 0, read));
		CHECK(s.width == 640 && s.height == 360 && s.alpha == 255 && s.off <= 6, "%ux%u, colours off by %d", s.width, s.height, s.off);
		CHECK(std::abs(once.Seconds() - seconds) < .1, "%g", once.Seconds());
		const unsigned most = Threads();
		printf("  %s, %u threads more\n", once.Description().c_str(), most - threads);
		CHECK(most <= threads + 12);
		for (int i = 0; i < pictures; i += 1 + i % 3) // in order, no seeks
			CHECK(Reaches(once, s, (i + .5) / rate, i, read));
		CHECK(once.Count().seeks == 0);
		CHECK(Reaches(once, s, seconds + 50, pictures - 1, read), "stays at its end");
		CHECK(Reaches(once, s, 1.01, 30, read), "back");
		CHECK(Reaches(once, s, 1.01 - 2.1 / rate, 28, read), "a little back, for good");
		CHECK(Reaches(once, s, 2.51, 75, read), "ahead");
		const auto seeks = once.Count().seeks;
		CHECK(seeks >= 2 && seeks <= 4, "%u", seeks);

		// Nobody asks, so nothing is decoded; the same time again needs nothing either.
		Sleep(100);
		const auto before = once.Count();
		Sleep(300);
		for (int i = 0; i < 20; ++i, Sleep(2))
			once.Show(2.51, s);
		CHECK(once.Count().decoded == before.decoded);

		once.Close();
		s.number = -1;
		CHECK(Reaches(once, s, 1.5, 45, read), "opens again where it is asked to");
		CHECK(once.Count().decoded - before.decoded < 60 && once.Count().seeks - before.seeks == 1, "%u decoded, %u seeks",
			once.Count().decoded - before.decoded, once.Count().seeks - before.seeks);

		VideoOptions looping{folder / L"h264.mp4"};
		looping.loop = true;
		VideoPlayer loop(looping);
		s.number = -1;
		CHECK(Reaches(loop, s, 100 * seconds + 2.51, 75, read), "starts in the middle of a round");
		const auto first = loop.Count().seeks;
		for (int i = 75; i < 75 + 2 * pictures + 10; ++i)
			CHECK(Reaches(loop, s, 100 * seconds + (i + .5) / rate, i % pictures, read));
		// A phase that wraps by itself is the same thing.
		for (int i = 85; i < 85 + pictures; ++i)
			CHECK(Reaches(loop, s, std::fmod((i + .5) / rate, seconds), i % pictures, read));
		CHECK(loop.Count().seeks == first, "%u seeks for coming round", loop.Count().seeks - first);

		// In real time at four times the speed: pictures are left out, the clock is not. A busy computer
		// gets three tries.
		double behind = 1e9;
		for (int attempt = 0; attempt < 3 && behind > 12; ++attempt) {
			int shown = 0, sum = 0;
			const auto begin = GetTickCount64();
			for (ULONGLONG now; (now = GetTickCount64()) - begin < 1200; Sleep(8)) {
				const double t = 4 * double(now - begin) / 1000 + 1;
				loop.Show(t, s);
				if (now - begin > 400) {
					sum += (int(std::floor(t * rate)) % pictures - s.number + pictures) % pictures;
					++shown;
				}
			}
			behind = double(sum) / shown;
		}
		printf("  four times as fast: %.1f pictures behind, %u decoded, %u shown\n", behind, loop.Count().decoded, loop.Count().delivered);
		CHECK(behind <= 20);
	}
	CHECK(Until(3000, [&] { return Threads() <= threads + 8; }), "%u threads, %u before", Threads(), threads);
}

static void Failing(const Folder &folder)
{
	std::ofstream(folder / L"broken.mp4", std::ios::binary) << "this is not a video";
	WriteWav(folder / L"sound.wav", 1, 16, 1, 48000, 1, Sine(440));
	for (const wchar_t *name : {L"broken.mp4", L"sound.wav", L"missing.mp4"}) {
		MemorySurface s;
		VideoPlayer player({folder / name});
		std::string error;
		CHECK(Until(3000, [&] { player.Show(0, s); error = player.Error(); return !error.empty(); }), "%ls", name);
		printf("  %ls: %s\n", name, error.c_str());
		const auto opened = Threads();
		player.Show(0, s);
		CHECK(!player.Open() && !s.uploads && Threads() <= opened, "tries again and again");
	}
}

static void Sizes(const Folder &folder)
{
	MemorySurface s;
	const auto read = [&] { return s.number; };
	VideoOptions options{folder / L"h264.mp4"};
	options.longest = 320;
	VideoPlayer capped(options);
	CHECK(Reaches(capped, s, .5, 15, read));
	CHECK(s.width == 320 && s.height == 180 && s.off <= 8 && s.alpha == 255, "%ux%u off by %d", s.width, s.height, s.off);
	options.width = 256;
	options.height = 256;
	VideoPlayer square(options);
	s.number = -1;
	CHECK(Reaches(square, s, .5, 15, read));
	CHECK(s.width == 256 && s.height == 256, "%ux%u", s.width, s.height);
	// 1080 rows are stored as 1088; the rest must not be seen.
	VideoPlayer full({folder / L"1080.mp4"});
	s.number = -1;
	CHECK(Reaches(full, s, .5, 15, read));
	CHECK(s.width == 1920 && s.height == 1080 && s.off <= 6, "%ux%u off by %d", s.width, s.height, s.off);
	if (GetFileAttributesW((folder / L"wmv.wmv").c_str()) != INVALID_FILE_ATTRIBUTES) {
		VideoPlayer old({folder / L"wmv.wmv"});
		s.number = -1;
		CHECK(Reaches(old, s, .5, 15, read));
	}
}

// Through a real device into the texture a script binds.
static void Textures(const Folder &folder, bool warp)
{
	Card card;
	if (!card.Create(warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE)) {
		printf("  no such device\n");
		return;
	}
	create_video_device = [](IDXGIAdapter *adapter, ID3D11Device **device) {
		return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			nullptr, 0, D3D11_SDK_VERSION, device, nullptr, nullptr);
	};
	D3D11_TEXTURE2D_DESC desc{};
	int off = 0;
	const auto play = [&](const wchar_t *name, bool srgb, UINT mips, int rounds) {
		D3D11Surface surface(card.device.Get(), {srgb, mips});
		surface.Use(card.context.Get());
		VideoOptions options{folder / name};
		options.loop = true;
		VideoPlayer player(options);
		const auto read = [&]() -> int {
			if (!surface.Texture())
				return -1;
			card.context->Flush();
			const auto pixels = card.Read(surface.Texture(), &desc);
			return Number(pixels.data(), desc.Width * 4, desc.Width, desc.Height, &off);
		};
		for (int i = 0; i < rounds; ++i)
			CHECK(Reaches(player, surface, (i * 2 + .5) / rate, i * 2 % pictures, read));
		const std::string how = player.Description();
		if (!how.empty())
			printf("  %ls: %s, colours off by %d\n", name, how.c_str(), off);
		ComPtr<ID3D11ShaderResourceView> view;
		CHECK(SUCCEEDED(card.device->CreateShaderResourceView(surface.Texture(), nullptr, &view)));
		if (mips != 1) {
			const auto pixels = card.Read(surface.Texture(), &desc, 3);
			CHECK(desc.MipLevels == 10 && Number(pixels.data(), desc.Width / 8 * 4, desc.Width / 8, desc.Height / 8) == (rounds - 1) * 2 % pictures, "%u levels", desc.MipLevels);
		}
		return player.Count();
	};
	const auto counts = play(L"h264.mp4", true, 1, 60);
	CHECK(desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB && desc.Width == 640 && desc.Height == 360 && desc.Usage == D3D11_USAGE_DEFAULT &&
		desc.ArraySize == 1 && desc.SampleDesc.Count == 1 && desc.MipLevels == 1 && !desc.MiscFlags && off <= 6, "off by %d", off);
	play(L"h264.mp4", false, 0, 4);
	CHECK(desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
	if (warp) {
		CHECK(!counts.hardware);
		return;
	}
	if (!counts.hardware) {
		printf("  this card does not decode\n");
		return;
	}
	play(L"1080.mp4", true, 1, 5);
	CHECK(off <= 6, "off by %d", off);

	// What playing one costs, and that it all comes back, reload after reload.
	const auto settled = [&] {
		double now = 0;
		Until(3000, [&] { card.context->ClearState(); card.context->Flush(); const double next = card.VideoMemory(); const bool still = next == now; now = next; Sleep(150); return still; });
		return now;
	};
	// With a device of its own for every round, which is harder on the card than what really happens.
	VideoDevice::linger = 0;
	double before = 0, playing = 0;
	unsigned handles = 0, threads = 0;
	for (int round = -4; round < 16; ++round) {
		if (!round) { // the first ones fill the caches of Windows and the driver
			before = settled();
			handles = Handles();
			threads = Threads();
		}
		D3D11Surface surface(card.device.Get(), {});
		surface.Use(card.context.Get());
		VideoOptions options{folder / L"1080.mp4"};
		options.loop = true;
		VideoPlayer player(options);
		const auto begin = GetTickCount64();
		CHECK(Until(20000, [&] { player.Show(double(GetTickCount64() - begin) / 1000, surface); card.context->Flush(); return player.Count().delivered > 12; }));
		if (!round)
			playing = card.VideoMemory(); // later rounds can begin before the last one is gone
	}
	CHECK(Until(3000, [&] { return Threads() <= threads + 1; }), "%u threads, %u before", Threads(), threads);
	const double after = settled();
	printf("  1080p on the card: %.0f MB before, %.0f playing, %.0f after 16 reloads; %u and %u handles\n", before, playing, after, handles, Handles());
	// NVIDIA's driver keeps a mutex and a section for each device that has decoded something.
	CHECK(after - before < 24 && Handles() <= handles + 2 * 16 + 12);
	VideoDevice::linger = 30000;

	// Sixty frames a second, and how many pictures make it.
	D3D11Surface surface(card.device.Get(), {});
	surface.Use(card.context.Get());
	VideoPlayer player({folder / L"1080.mp4"});
	LARGE_INTEGER f, a, b;
	QueryPerformanceFrequency(&f);
	double spent = 0, worst = 0;
	int frames = 0;
	CHECK(Until(3000, [&] { player.Show(0, surface); return surface.Texture() != nullptr; }));
	const auto begin = GetTickCount64();
	for (ULONGLONG now; (now = GetTickCount64()) - begin < 900; Sleep(8), ++frames) {
		QueryPerformanceCounter(&a);
		player.Show(double(now - begin) / 1000, surface);
		QueryPerformanceCounter(&b);
		card.context->Flush();
		const double ms = double(b.QuadPart - a.QuadPart) / double(f.QuadPart) * 1000;
		spent += ms;
		worst = std::max(worst, ms);
	}
	printf("  real time: %u pictures in 0.9 s, the frame pays %.3f ms on average, %.2f at worst\n", player.Count().delivered, spent / frames, worst);
	CHECK(player.Count().delivered >= 22);
}

// Arguments pick parts by name; without any that does, all of them run.
int main(int count, char **names)
{
	const MediaApartment apartment;
	const auto begin = GetTickCount64();
	setvbuf(stdout, nullptr, _IONBF, 0);
	MFStartup(MF_VERSION);
	{
		const Folder folder;
		CHECK(WriteVideo(folder / L"h264.mp4", MFVideoFormat_H264, 640, 360));
		CHECK(WriteVideo(folder / L"1080.mp4", MFVideoFormat_H264, 1920, 1080, 40));
		if (!WriteVideo(folder / L"wmv.wmv", MFVideoFormat_WMV3, 640, 360)) {
			std::error_code ignored;
			std::filesystem::remove(folder / L"wmv.wmv", ignored);
		}
		const std::pair<const char *, std::function<void()>> parts[] = {
			{"conversion", [] { Conversion(); }}, {"playing", [&] { Playing(folder, false); }}, {"nv12", [&] { Playing(folder, true); }},
			{"failing", [&] { Failing(folder); }}, {"sizes", [&] { Sizes(folder); }},
			{"warp", [&] { Textures(folder, true); }}, {"card", [&] { Textures(folder, false); }}};
		const auto named = [&](std::string_view name) { return std::find(names + 1, names + count, name) != names + count; };
		const bool all = std::none_of(std::begin(parts), std::end(parts), [&](const auto &part) { return named(part.first); });
		for (const auto &[name, part] : parts) {
			if (!all && !named(name))
				continue;
			const int before = failures;
			printf("%s\n", name);
			part();
			printf("  %s, %llu ms so far\n", failures == before ? "ok" : "FAILED", GetTickCount64() - begin);
		}
	}
	printf(failures ? "FAILED: %d checks\n" : "PASS video\n", failures);
	return failures != 0;
}
