// Sounds from file to speaker, without the speaker: decoding, mixing, the voices of a script,
// and what is left behind afterwards. Only silence is ever sent to the real output device.
// alone
#include "media.h"
#define private public // how loud a voice was told to be is nobody's business but this test's
#include "../../DirectX11/Mira/Audio.h"
#undef private
#include "../../DirectX11/Mira/MediaFoundation.cpp"
#include "../../DirectX11/Mira/AudioMixer.cpp"
#include "../../DirectX11/Mira/AudioDecode.cpp"
#include "../../DirectX11/Mira/AudioOutput.cpp"
#include "../../DirectX11/Mira/Audio.cpp"
#include "../../DirectX11/Mira/GameVolume.cpp"
#include "../../DirectX11/Mira/NativeSound.cpp"
#include "../../DirectX11/Mira/AudioMusic.h"
#include <thread>

using namespace Mira;

static std::vector<float> Floats(AudioSource &source, int64_t first, uint32_t count, bool loop = false)
{
	std::vector<float> out(size_t(count) * 2);
	source.Fetch(first, count, loop, out.data());
	return out;
}

static void Formats(const Folder &folder)
{
	struct { const wchar_t *name; int tag, bits, channels, rate; bool extensible; } waves[] = {
		{L"u8-mono-22k.wav", 1, 8, 1, 22050}, {L"s16-stereo-44k.wav", 1, 16, 2, 44100}, {L"s16-mono-8k.wav", 1, 16, 1, 8000},
		{L"s24-stereo-48k.wav", 1, 24, 2, 48000}, {L"s24-stereo-96k-ex.wav", 1, 24, 2, 96000, true}, {L"f32-mono-48k.wav", 3, 32, 1, 48000},
		{L"s16-stereo-48k.wav", 1, 16, 2, 48000}};
	const Wave both = [](double t, int c) { return .5 * std::sin(2 * pi * (c ? 1500 : 1000) * t); };
	const auto check = [&](const wchar_t *name, int channels, double slack) {
		double seconds = 0;
		const auto clip = DecodeClip(folder / name, &seconds);
		CHECK(clip != nullptr);
		if (!clip)
			return;
		const double length = double(clip->Length()) / 48000;
		const auto samples = Floats(*clip, 24000, 48000);
		const double left = Tone(samples.data(), 48000, 0, 1000), right = Tone(samples.data(), 48000, 1, channels == 1 ? 1000 : 1500);
		const double wrong = Tone(samples.data(), 48000, 1, channels == 1 ? 1500 : 1000);
		printf("  %-24ls %.3f s, left %.3f, right %.3f, elsewhere %.4f\n", name, length, left, right, wrong);
		CHECK(std::abs(length - 2) <= slack, "%ls: %.4f s", name, length);
		CHECK(std::abs(left - .5) < .02 && std::abs(right - .5) < .02 && wrong < .01, "%ls", name);
		CHECK(clip->Bytes() <= size_t(length * 48000 * channels * 2 * 1.15) + 64, "%ls takes %zu bytes", name, clip->Bytes());
	};
	for (const auto &w : waves) {
		WriteWav(folder / w.name, w.tag, w.bits, w.channels, w.rate, 2, w.channels == 1 ? Sine(1000) : both, w.extensible);
		check(w.name, w.channels, .002);
	}
	struct { const wchar_t *name; GUID type; } codecs[] = {{L"a.m4a", MFAudioFormat_AAC}, {L"a.aac", MFAudioFormat_AAC}, {L"a.mp3", MFAudioFormat_MP3},
		{L"a.wma", MFAudioFormat_WMAudioV9}, {L"a.flac", MFAudioFormat_FLAC}};
	int encoded = 0;
	for (const auto &codec : codecs) {
		if (!WriteEncoded(folder / codec.name, codec.type, 2, 44100, 2, both)) {
			printf("  %ls: Windows has no encoder here\n", codec.name);
			continue;
		}
		++encoded;
		check(codec.name, 2, .16);
	}
	CHECK(encoded >= 4, "only %d compressed formats could be made", encoded);

	// The 48 kHz file must come through without any resampling.
	double seconds;
	const auto exact = DecodeClip(folder / L"s16-stereo-48k.wav", &seconds);
	const auto samples = Floats(*exact, 0, 96000);
	double worst = 0;
	for (size_t i = 0; i < 96000; ++i)
		worst = std::max(worst, std::abs(samples[i * 2] - both(double(i) / 48000, 0)));
	CHECK(worst < 1e-4, "off by %g", worst);

	bool refused = false;
	std::ofstream(folder / L"broken.wav", std::ios::binary) << "this is not a sound";
	try { DecodeClip(folder / L"broken.wav", &seconds); } catch (const std::exception &e) { refused = true; printf("  broken file: %s\n", e.what()); }
	CHECK(refused);
	refused = false;
	try { DecodeClip(folder / L"missing.wav", &seconds); } catch (const std::exception &) { refused = true; }
	CHECK(refused);
	WriteWav(folder / L"long.wav", 1, 16, 1, 8000, 125, Sine(500));
	CHECK(!DecodeClip(folder / L"long.wav", &seconds) && std::abs(seconds - 125) < .01, "%g", seconds);
}

struct Ramp final : AudioSource { // frame n is n / 65536, so any slip shows
	int64_t length;
	std::atomic<bool> *gone;
	explicit Ramp(int64_t length, std::atomic<bool> *gone = nullptr) : length(length), gone(gone) {}
	~Ramp() { length = -12345; if (gone) *gone = true; }
	uint32_t Fetch(int64_t first, uint32_t count, bool loop, float *out) override
	{
		CHECK(length >= 0, "read after it was freed");
		for (uint32_t i = 0; i < count; ++i) {
			int64_t at = first + i;
			if (loop) at = (at % length + length) % length;
			out[i * 2] = out[i * 2 + 1] = at < 0 || at >= length ? 0 : float(at) / 65536;
		}
		return count;
	}
	int64_t Length() const override { return length; }
};

static void Mixing()
{
	AudioMixer mixer;
	std::vector<float> out(96000 * 2);
	CHECK(!mixer.Mix(out.data(), 480, 0));

	Ramp ramp(1000);
	mixer.Send(3, {&ramp, 1, 0, 1, 1, true});
	CHECK(mixer.Waiting());
	CHECK(mixer.Mix(out.data(), 4321, 0));
	CHECK(!mixer.Waiting());
	int slips = 0;
	for (int i = 0; i < 4321; ++i)
		slips += out[size_t(i) * 2] != float(i % 1000) / 65536;
	CHECK(!slips, "%d frames out of place in a loop", slips);
	CHECK(mixer.Heard(3).start == 1 && mixer.Heard(3).live && mixer.Heard(3).at == 321, "%g", mixer.Heard(3).at);
	CHECK(mixer.Holds(&ramp));
	mixer.Send(3, {});
	mixer.Mix(out.data(), 960, 0);
	CHECK(!mixer.Holds(&ramp) && !mixer.Heard(3).live && out[959 * 2] == 0);

	// Without a loop it ends by itself, exactly at the end.
	mixer.Send(0, {&ramp, 2, 990, 1, 1, false});
	mixer.Mix(out.data(), 480, 0);
	CHECK(!mixer.Heard(0).live && !mixer.Holds(&ramp));

	// Speed and gain, measured
	std::vector<int16_t> sine(48000);
	for (int i = 0; i < 48000; ++i)
		sine[size_t(i)] = int16_t(std::lround(16384 * std::sin(2 * pi * 1000 * i / 48000)));
	AudioClip clip(std::vector<int16_t>(sine), 1);
	for (const float speed : {.5f, 1.f, 1.5f, 2.f, 4.f}) {
		AudioMixer m;
		m.Send(0, {&clip, 1, 0, .5f, speed, true});
		m.Mix(out.data(), 96000, 0);
		const double tone = Tone(out.data() + 48000, 48000, 0, 1000 * speed);
		CHECK(std::abs(tone - .25) < (speed > 2 ? .01 : .004), "speed %g: %g", speed, tone);
	}

	// Starts, stops, seeks and volume changes do not click: no step beyond what the sines themselves do.
	AudioMixer m;
	m.Send(0, {&clip, 1, 100, 1, 1, true});
	for (int i = 0; i < 100; ++i) {
		if (i == 20) m.Send(0, {&clip, 2, 30000, 1, 1, true});
		if (i == 40) m.Send(0, {&clip, 2, 0, .1f, 1, true});
		if (i == 50) m.Volume(0);
		if (i == 60) m.Volume(1);
		if (i == 80) m.Send(0, {});
		m.Mix(out.data() + i * 960, 480, 0);
	}
	float step = 0;
	for (int i = 1; i < 48000; ++i)
		step = std::max(step, std::abs(out[size_t(i) * 2] - out[size_t(i) * 2 - 2]));
	CHECK(step < .075f, "jumps by %g", step);
	CHECK(Tone(out.data() + 53 * 960, 480 * 6, 0, 1000) < 1e-6);

	// A pause keeps the place, and comes and goes without a click either.
	for (int i = 0; i < 60; ++i) {
		m.Send(2, {&clip, 9, 0, 1, 1, true, i >= 20 && i < 40});
		m.Mix(out.data() + i * 960, 480, 0);
		if (i == 25 || i == 39)
			CHECK(std::abs(m.Heard(2).at - 9840) <= 480 && m.Heard(2).live, "%g", m.Heard(2).at);
	}
	step = 0;
	for (int i = 1; i < 60 * 480; ++i)
		step = std::max(step, std::abs(out[size_t(i) * 2] - out[size_t(i) * 2 - 2]));
	CHECK(step < .075f && Tone(out.data() + 22 * 960, 480 * 16, 0, 1000) < 1e-6, "jumps by %g", step);
	m.Send(2, {});
	m.Mix(out.data(), 960, 0);

	// The lease of a followed sound
	m.Send(1, {&clip, 5, 0, 1, 1, true, false, 1000});
	m.Mix(out.data(), 480, 990);
	CHECK(m.Heard(1).live);
	m.Mix(out.data(), 960, 1001);
	CHECK(!m.Heard(1).live);
}

// Voices come and go as fast as they can while the mixer runs. Nothing it reads may be freed.
static void Racing()
{
	AudioMixer mixer;
	std::atomic<bool> done{};
	std::thread audio([&] {
		std::vector<float> out(480 * 2);
		while (!done)
			mixer.Mix(out.data(), 480, 0);
		mixer.Drop();
	});
	struct Old { std::unique_ptr<Ramp> ramp; std::unique_ptr<std::atomic<bool>> gone; };
	std::array<std::unique_ptr<Ramp>, AudioMixer::voices> now;
	std::vector<std::unique_ptr<Ramp>> retired;
	uint32_t start = 0;
	size_t most = 0;
	for (const auto end = GetTickCount64() + 1500; GetTickCount64() < end;) {
		const uint32_t v = start % AudioMixer::voices;
		auto next = start % 3 ? std::make_unique<Ramp>(5000) : nullptr;
		mixer.Send(v, {next.get(), ++start, double(start % 100), 1, start % 5 ? 1.f : 1.3f, true});
		if (now[v])
			retired.push_back(std::move(now[v]));
		now[v] = std::move(next);
		std::erase_if(retired, [&](const auto &r) { return !mixer.Holds(r.get()); });
		most = std::max(most, retired.size());
	}
	done = true;
	audio.join();
	std::erase_if(retired, [&](const auto &r) { return !mixer.Holds(r.get()); });
	CHECK(retired.empty(), "%zu left", retired.size());
	printf("  %u orders, at most %zu sources waiting to be freed\n", start, most);
	// How many wait depends on how long the mixing thread is kept from running; only the end matters.
	CHECK(start > 10000);
}

static bool Idle(int ms = 6000)
{
	if (Until(ms, [] { AudioFrame(true); const auto c = CountAudio(); return !c.output_thread && !c.voices && !c.streams && !c.retired; }))
		return true;
	const auto c = CountAudio();
	printf("  still there: thread %u, %u voices, %u streams, %u sources\n", c.output_thread, c.voices, c.streams, c.retired);
	return false;
}

static void Voices(const Folder &folder)
{
	UseAudioDevice(false);
	WriteWav(folder / L"five.wav", 1, 16, 1, 48000, 5, Sine(440));
	WriteWav(folder / L"short.wav", 1, 16, 1, 48000, .3, Sine(440));
	WriteWav(folder / L"long.wav", 1, 16, 1, 8000, 125, Sine(500));
	const auto options = [&](const wchar_t *name) { SoundOptions o; o.path = folder / name; return o; };
	const unsigned threads = Threads();
	{
		Sound a(options(L"five.wav")), b(options(L"FIVE.wav")), brief(options(L"short.wav")), broken(options(L"broken.wav"));
		CHECK(Threads() == threads && !CountAudio().files, "threads or samples before anything plays");
		CHECK(a.Position() == -1);
		a.Play(1, false, 1.5, 1);
		CHECK(a.Position() >= 0, "asked for, so not silent");
		CHECK(Until(2000, [&] { return a.Position() > 1.6; }), "%g", a.Position());
		b.Play(1, true, 0, 1);
		CHECK(Until(2000, [&] { return b.Position() > .05; }));
		CHECK(CountAudio().files == 1 && CountAudio().voices == 2, "one copy of the samples for two voices");
		const double before = a.Position();
		const auto t0 = GetTickCount64();
		Sleep(300);
		CHECK(std::abs(a.Position() - before - double(GetTickCount64() - t0) / 1000) < .04, "clock");
		a.Seek(4.9);
		CHECK(Until(1000, [&] { AudioFrame(true); return a.Position() == -1; }), "ends at its end");
		b.Seek(4.9);
		Sleep(200);
		CHECK(b.Position() >= 0 && b.Position() < .4, "loops: %g", b.Position());
		b.Loop(false);
		b.Seek(4.95);
		CHECK(Until(1000, [&] { return b.Position() == -1; }));
		brief.Play(1, false, 0, 1);
		CHECK(Until(1000, [&] { return brief.Position() > 0; }));
		brief.Stop();
		CHECK(brief.Position() == -1);
		broken.Play(1, false, 0, 1);
		std::string error;
		CHECK(Until(2000, [&] { error = broken.Error(); return !error.empty(); }));
		CHECK(broken.Error().empty(), "reported once");
	}
	CHECK(Idle());
	CHECK(!CountAudio().files && !CountAudio().bytes, "samples freed with the last section that names them");

	// Nine at once: the oldest makes room, but a loop goes last.
	{
		std::vector<std::unique_ptr<Sound>> nine;
		for (int i = 0; i < 9; ++i) {
			nine.push_back(std::make_unique<Sound>(options(L"five.wav")));
			if (i < 8) {
				nine[size_t(i)]->Play(.1f, i == 0, 0, 1);
				CHECK(Until(1000, [&] { return nine[size_t(i)]->Position() > .02; }));
			}
		}
		CHECK(CountAudio().voices == 8);
		nine[8]->Play(.1f, false, 0, 1);
		CHECK(Until(1000, [&] { return nine[8]->Position() > .02; }));
		CHECK(CountAudio().voices == 8 && nine[0]->Position() >= 0 && nine[1]->Position() == -1 && nine[2]->Position() >= 0);
	}
	CHECK(Idle());

	// A sound that follows an animation: keeps its place, jumps with it, stops when it stops.
	{
		Sound clip(options(L"five.wav")), file(options(L"long.wav"));
		const auto run = [&](double from, double speed, int ms, float given, Sound &a) {
			double at = from;
			for (auto begin = GetTickCount64(), now = begin; now - begin < ULONGLONG(ms); now = GetTickCount64()) {
				at = from + speed * double(now - begin) / 1000;
				a.Follow(at, 1, false, given);
				AudioFrame(true);
				Sleep(7);
			}
			return a.Position() - at;
		};
		double off = run(.5, 1, 500, 1, clip);
		CHECK(std::abs(off) < .06, "follows: %g", off);
		off = run(3, 1, 300, 1, clip);
		CHECK(std::abs(off) < .06, "jumps: %g", off);
		off = run(1, .5, 600, .5f, clip);
		CHECK(std::abs(off) < .06, "half speed: %g", off);
		CHECK(Until(600, [&] { clip.Follow(2, 1, false); AudioFrame(true); return clip.Position() == -1; }), "a pause falls silent");
		run(1, 1, 100, 1, clip);
		CHECK(clip.Position() > 0);
		CHECK(Until(600, [&] { return clip.Position() == -1; }), "no longer drawn, so silent");
		run(4.8, 1, 400, 1, clip);
		CHECK(clip.Position() == -1, "past its end");
		// One that is decoded while it plays has to make up for the time it takes to open.
		off = run(60, 1, 1500, 1, file);
		CHECK(std::abs(off) < .1, "a stream follows: %g", off);
		off = run(20, 1, 1500, 1, file);
		CHECK(std::abs(off) < .1 && CountAudio().streams <= 2, "and jumps: %g, %u open", off, CountAudio().streams);
	}
	CHECK(Idle());

	// Long files are decoded while they play and never kept.
	{
		Sound music(options(L"long.wav"));
		SoundOptions streamed = options(L"five.wav");
		streamed.stream = true;
		Sound dripped(streamed);
		music.Play(1, false, 60, 1);
		dripped.Play(1, true, 4.5, 1);
		CHECK(Until(3000, [&] { return music.Position() > 60.2 && dripped.Position() >= 0 && dripped.Position() < 2 && CountAudio().streams == 2; }), "%g %g", music.Position(), dripped.Position());
		CHECK(!CountAudio().files && !CountAudio().bytes);
		const double at = music.Position();
		const auto t0 = GetTickCount64();
		Sleep(1500);
		CHECK(std::abs(music.Position() - at - double(GetTickCount64() - t0) / 1000) < .05, "keeps up: %g", music.Position() - at);
		music.Seek(124.8);
		CHECK(Until(2000, [&] { return music.Position() == -1; }), "%g", music.Position());
	}
	CHECK(Idle());
	CHECK(Until(12000, [&] { return Threads() <= threads + 6; }), "%u threads, %u before", Threads(), threads);
}

// The player for soundtracks: what it tells has to be good enough to dance to.
static void Soundtrack(const Folder &folder)
{
	UseAudioDevice(false);
	WriteWav(folder / L"track.wav", 1, 16, 2, 44100, 20, Sine(330));
	WriteWav(folder / L"jingle.wav", 1, 16, 1, 48000, .4, Sine(330));
	std::ofstream(folder / L"broken.wav", std::ios::binary) << "this is not a sound";
	{
		Music music;
		CHECK(!music.report().running && !music.report().finished);
		music.pause(true);
		music.stop();
		music.play(folder / L"track.wav", 3, .5f);
		CHECK(media_in_use);
		CHECK(Until(3000, [&] { return music.report().running; }));
		auto now = music.report();
		CHECK(now.position >= 3 && now.position < 3.3 && std::abs(now.length - 20) < .01 && now.error.empty(), "%g of %g", now.position, now.length);

		// Read like a frame loop does: it never steps back, and moves with the real clock.
		LARGE_INTEGER frequency, a, b;
		QueryPerformanceFrequency(&frequency);
		QueryPerformanceCounter(&a);
		const double first = music.report().position;
		double last = first, back = 0, worst = 0;
		for (int i = 0; i < 300; ++i, Sleep(1)) {
			const double at = music.report().position;
			QueryPerformanceCounter(&b);
			back = std::max(back, last - at);
			worst = std::max(worst, std::abs(at - first - double(b.QuadPart - a.QuadPart) / double(frequency.QuadPart)));
			last = at;
		}
		printf("  position: off by %.1f ms at most, back by %.1f\n", worst * 1000, back * 1000);
		CHECK(back < .02 && worst < .04);

		music.pause(true);
		Sleep(60);
		const double held = music.report().position;
		Sleep(200);
		CHECK(music.report().running && std::abs(music.report().position - held) < 1e-3, "%g then %g", held, music.report().position);
		music.pause(false);
		CHECK(Until(1000, [&] { return music.report().position > held + .1; }));
		music.seek(12);
		CHECK(Until(3000, [&] { const auto r = music.report(); return r.running && r.position >= 12 && r.position < 12.5; }));
		// Eight sounds more do not take its voice.
		std::vector<std::unique_ptr<Sound>> crowd;
		for (int i = 0; i < 9; ++i) {
			crowd.push_back(std::make_unique<Sound>(SoundOptions{folder / L"jingle.wav"}));
			crowd.back()->Play(.1f, true, 0, 1);
		}
		Sleep(100);
		CHECK(music.report().running && CountAudio().voices == 8);
		crowd.clear();
		music.seek(19.9);
		CHECK(Until(3000, [&] { return music.report().finished; }));
		CHECK(!music.report().running && music.report().error.empty());
		AudioFrame(true);
		CHECK(music.report().finished, "still so after the voice is given back");
		music.seek(1);
		CHECK(Until(3000, [&] { return music.report().running; }), "plays again");
		music.stop();
		CHECK(!music.report().running && !music.report().finished);
		music.play(folder / L"broken.wav");
		CHECK(Until(3000, [&] { return !music.report().error.empty(); }) && !music.report().running);
	}
	CHECK(Idle());
}

// The samples a stream delivers are the ones in the file, across a loop as well.
static void Streaming(const Folder &folder)
{
	const Wave wave = [](double t, int) { return .4 * std::sin(2 * pi * 100 * t) + .2 * std::sin(2 * pi * 37 * t); };
	WriteWav(folder / L"stream.wav", 1, 16, 2, 48000, 1.5, wave);
	AudioStream stream(folder / L"stream.wav", .25, true);
	double worst = 0;
	std::vector<float> out(480 * 2);
	for (int64_t at = 0; at < 48000 * 6; at += 480) {
		stream.Fill();
		CHECK(stream.Fetch(at, 480, false, out.data()) == 480, "ran dry at %lld", at);
		stream.Release(at + 480);
		for (int i = 0; i < 480; ++i)
			worst = std::max(worst, std::abs(double(out[size_t(i) * 2]) - wave(double((at + i + 12000) % 72000) / 48000, 0)));
	}
	CHECK(worst < 1e-4, "off by %g", worst);
}

// The audio thread allocates nothing and takes no lock, with and without a device.
static void Quietly(const Folder &folder)
{
	CHECK(CallCounter::Install());
	WriteWav(folder / L"silence.wav", 1, 16, 2, 44100, 10, [](double, int) { return 0.; });
	for (const bool device : {false, true}) {
		CHECK(Idle()); // the thread asks only when it starts
		UseAudioDevice(device);
		const auto opened = CountAudio().opened;
		std::vector<std::unique_ptr<Sound>> sounds;
		for (int i = 0; i < 8; ++i) {
			SoundOptions o;
			o.path = folder / L"silence.wav";
			o.stream = i == 7;
			sounds.push_back(std::make_unique<Sound>(o));
			sounds.back()->Play(1, true, 0, i % 2 ? 1.f : 1.1f);
		}
		// Windows can take seconds to open the device when the computer is busy.
		CHECK(Until(15000, [&] { return CountAudio().voices == 8 && sounds[7]->Position() > .1; }));
		if (device && CountAudio().opened == opened) {
			printf("  no output device here: %s\n", AudioError().c_str());
			continue;
		}
		CallCounter::heap = CallCounter::locks = 0;
		CallCounter::thread = CountAudio().output_thread;
		const auto blocks = CountAudio().blocks;
		const double at = sounds[1]->Position();
		const auto t0 = GetTickCount64();
		for (int i = 0; i < 100; ++i) { // the game's side stays busy
			sounds[size_t(i) % 7]->Gain(float(i % 10) / 10);
			if (i % 20 == 0)
				sounds[2]->Seek(i / 20.);
			AudioFrame(true);
			Sleep(10);
		}
		double drift = sounds[1]->Position() - at - double(GetTickCount64() - t0) / 1000;
		drift -= 10 * std::round(drift / 10); // the file is ten seconds long and repeats
		CallCounter::thread = 0;
		printf("  %s: %u blocks in a second, %u heap calls, %u locks, clock off by %.0f ms\n", device ? "device" : "no device",
			CountAudio().blocks - blocks, CallCounter::heap.load(), CallCounter::locks.load(), drift * 1000);
		// Finding out whether it may end takes a lock, but only after two seconds of silence.
		CHECK(CallCounter::heap == 0 && CallCounter::locks == 0);
		CHECK(CountAudio().blocks - blocks > 50 && std::abs(drift) < .05);
		if (device) {
			const auto before = CountAudio().opened;
			AudioBank::Get().output.Move();
			CHECK(Until(2000, [&] { return CountAudio().opened > before; }), "takes the new default device");
			const double again = sounds[1]->Position();
			CHECK(Until(1000, [&] { return sounds[1]->Position() > again + .1; }));
		}
	}
	CHECK(Idle());
	UseAudioDevice(false);
}

// What a config reload does, over and over.
static void Reloads(const Folder &folder)
{
	UseAudioDevice(false);
	WriteWav(folder / L"five.wav", 1, 16, 1, 48000, 5, Sine(440));
	WriteWav(folder / L"short.wav", 1, 16, 1, 48000, .3, Sine(440));
	WriteWav(folder / L"long.wav", 1, 16, 1, 8000, 125, Sine(500));
	CHECK(WriteEncoded(folder / L"a.m4a", MFAudioFormat_AAC, 2, 44100, 2, Sine(1000)));
	const auto round = [&](bool changed) {
		std::vector<std::unique_ptr<Sound>> sounds;
		for (const wchar_t *name : {L"five.wav", L"short.wav", L"a.m4a", L"long.wav"}) {
			SoundOptions o;
			o.path = folder / name;
			sounds.push_back(std::make_unique<Sound>(o));
			sounds.back()->Play(1, true, 0, 1);
		}
		CHECK(Until(3000, [] { return CountAudio().voices == 4; }));
		if (changed)
			WriteWav(folder / L"short.wav", 1, 16, 1, 48000, .4, Sine(440));
	};
	for (int i = 0; i < 4; ++i)
		round(false);
	AudioFrame(true);
	CHECK(Idle());
	Sleep(300);
	const unsigned handles = Handles(), threads = Threads();
	for (int i = 0; i < 30; ++i) {
		round(i % 7 == 3);
		if (i % 3)
			AudioFrame(true);
	}
	CHECK(Idle());
	Sleep(300);
	printf("  30 reloads: %u handles before, %u after; %u threads before, %u after\n", handles, Handles(), threads, Threads());
	// Windows' own work threads come and go with a few handles each; one for every reload would be thirty.
	CHECK(Handles() <= handles + 15 && Threads() <= threads + 2);
	CHECK(!CountAudio().files && !CountAudio().streams && !CountAudio().retired);

	// The samples of unchanged files are not decoded again.
	auto o = SoundOptions{folder / L"five.wav"};
	auto old = std::make_unique<Sound>(o);
	old->Play(1, true, 0, 1);
	CHECK(Until(2000, [&] { return old->Position() > 0 && CountAudio().files == 1; }));
	old.reset();
	Sound fresh(o);
	AudioFrame(true);
	CHECK(CountAudio().files == 1, "kept over a reload");
}

// Sections as EFMR has them: what they take, which file is next, cooldowns, fades, and music that steps back.
static void Shots(const Folder &folder)
{
	UseAudioDevice(false);
	const wchar_t *files[] = {L"one.wav", L"two.wav", L"three.wav"};
	for (const wchar_t *file : files)
		WriteWav(folder / file, 1, 16, 1, 48000, 5, Sine(440));
	WriteWav(folder / L"music.wav", 1, 16, 1, 48000, 30, Sine(330));
	const auto path = [&](const std::wstring &file) { return std::wstring(folder / file.c_str()); };
	std::string error, note;
	const auto parse = [&](std::initializer_list<NativeSound::Line> lines) {
		error.clear();
		note.clear();
		return NativeSound::Parse(std::vector<NativeSound::Line>(lines), path, error, note);
	};
	CHECK(!parse({}) && error == "needs file or files");
	CHECK(!parse({{"file", L"one.wav"}, {"files", L"two.wav"}}) && error == "needs either file or files");
	CHECK(!parse({{"file", L"one.wav"}, {"volume", L"5"}}) && error == "wrong value of volume");
	CHECK(!parse({{"file", L"one.wav"}, {"pitch", L"1.2, 0.8"}}) && error == "wrong value of pitch");
	CHECK(!parse({{"file", L"one.wav"}, {"echo", L"1"}}) && error == "unknown setting echo");
	CHECK(!parse({{"file", L"one.wav"}, {"file", L"one.wav"}}) && error == "missing or duplicate setting file");
	CHECK(!parse({{"files", L"one.wav, , two.wav"}}) && !parse({{"file", L"one.wav"}, {"pick", L"any"}}) && !parse({{"file", L"one.wav"}, {"bus", L"fx"}}));
	CHECK(parse({{"file", L"one.wav"}, {"spatial", L"On"}, {"bone", L"Bip001 Head"}, {"model", L"somebody"}, {"min_distance", L"1"}, {"max_distance", L"20"}}) && !note.empty());

	// A clock of the test, so that nothing waits.
	double clock = 100;
	const auto run = [&](double seconds) {
		for (const double end = clock + seconds; clock < end - 1e-6;)
			NativeSound::FrameAll(clock += 1 / 60.);
	};
	const auto voices = [] {
		std::vector<std::wstring> out;
		std::lock_guard lock(AudioBank::Get().guard);
		for (const Sound *owner : AudioBank::Get().owners)
			if (owner && !owner->defaults.music)
				out.push_back(std::filesystem::path(owner->defaults.path).filename().wstring());
		return out;
	};
	const auto gain = [] {
		std::lock_guard lock(AudioBank::Get().guard);
		for (const Sound *owner : AudioBank::Get().owners)
			if (owner && !owner->defaults.music)
				return owner->state->order.gain;
		return -1.f;
	};
	{
		const auto shots = parse({{"files", L"one.wav, two.wav, three.wav"}, {"pick", L"in_order"}, {"cooldown", L"2"}, {"volume", L"0.5"}, {"pitch", L"0.9, 1.1"}});
		CHECK(shots && error.empty() && note.empty());
		shots->Play();
		CHECK(voices().empty(), "before the end of the frame");
		run(.02);
		CHECK(Until(3000, [&] { return voices().size() == 1; }) && voices()[0] == L"one.wav" && std::abs(gain() - .5f) < 1e-6f);
		shots->Play();
		run(1);
		CHECK(voices().size() == 1, "within the cooldown");
		run(1.1);
		shots->Play();
		run(.02);
		CHECK(Until(3000, [&] { return voices().size() == 2; }));
		shots->Play();
		shots->Stop(); // the last one of a frame counts
		run(3);
		CHECK(voices().empty());
	}
	{
		const auto same = parse({{"files", L"one.wav, two.wav, three.wav"}});
		std::wstring last;
		for (int i = 0; i < 12; ++i) {
			same->Play();
			run(.02);
			CHECK(Until(3000, [&] { return voices().size() == 1; }));
			CHECK(!voices().empty() && voices()[0] != last, "the same again");
			last = voices().empty() ? L"" : voices()[0];
			same->Stop();
			run(.2);
		}
	}
	{
		const auto hum = parse({{"file", L"one.wav"}, {"loop", L"on"}, {"fade", L"1"}});
		hum->Play();
		run(.5);
		CHECK(Until(3000, [&] { return std::abs(gain() - .5f) < .05f; }), "%g halfway through a fade", gain());
		run(.6);
		CHECK(gain() == 1);
		hum->Stop();
		run(.5);
		CHECK(std::abs(gain() - .5f) < .05f, "%g", gain());
		run(.6);
		CHECK(voices().empty());
	}
	{
		Music music;
		music.play(folder / L"music.wav", 0, .8f);
		CHECK(Until(3000, [&] { return music.report().running; }));
		const auto level = [] {
			AudioFrame(true);
			std::lock_guard lock(AudioBank::Get().guard);
			for (const Sound *owner : AudioBank::Get().owners)
				if (owner && owner->defaults.music)
					return owner->state->order.gain;
			return -1.f;
		};
		CHECK(level() == .8f);
		const auto voice = parse({{"file", L"two.wav"}, {"duck_music", L"on"}});
		voice->Play();
		run(.02);
		CHECK(Until(3000, [&] { return std::abs(level() - .28f) < 1e-3f; }), "%g", level());
		music.volume(.4f);
		CHECK(std::abs(level() - .14f) < 1e-3f, "%g", level());
		voice->Stop();
		run(.2);
		CHECK(Until(3000, [&] { return std::abs(level() - .4f) < 1e-3f; }), "%g", level());
	}
	CHECK(Idle());
}

// Silence, played as a game plays its sound: to the default session of its process.
struct Quiet {
	ComPtr<IAudioClient> client;
	ComPtr<ISimpleAudioVolume> volume, ours;
	explicit Quiet()
	{
		ComPtr<IMMDeviceEnumerator> devices;
		ComPtr<IMMDevice> device;
		ComPtr<IAudioSessionManager> sessions;
		ComPtr<IAudioRenderClient> output;
		const WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
		UINT32 frames = 0;
		BYTE *data = nullptr;
		if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
			FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
			FAILED(device->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr, &sessions)) ||
			FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) ||
			FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 10000000, 0, &format, nullptr)) ||
			FAILED(client->GetBufferSize(&frames)) || FAILED(client->GetService(IID_PPV_ARGS(&output))) ||
			FAILED(output->GetBuffer(frames, &data)) || FAILED(output->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT)) || FAILED(client->Start()))
			return;
		sessions->GetSimpleAudioVolume(nullptr, FALSE, &volume);
		sessions->GetSimpleAudioVolume(&AudioOutput::session, FALSE, &ours);
	}
	~Quiet() { if (client) client->Stop(); }
	static float Of(const ComPtr<ISimpleAudioVolume> &v)
	{
		float level = -1;
		v->GetMasterVolume(&level);
		return level;
	}
	float Level() const { return Of(volume); }
};
static bool Near(float a, float b) { return std::abs(a - b) < .004f; }

// The game's volume goes down while the music plays, and always comes back. All of it is silence.
static void Ducking(const Folder &folder)
{
	Quiet game;
	if (!game.volume || !game.ours) {
		printf("  no output device here\n");
		return;
	}
	const auto note = std::filesystem::path(folder / L"mira-game-volume.txt");
	const auto noted = [&] { return std::filesystem::exists(note); };
	game.volume->SetMasterVolume(.8f, nullptr);
	UseAudioDevice(true);
	WriteWav(folder / L"silence.wav", 1, 16, 2, 44100, 10, [](double, int) { return 0.; });
	{
		Sound music(SoundOptions{folder / L"silence.wav"});
		music.Play(1, true, 0, 1);
		CHECK(Until(15000, [&] { return music.Position() > .1; }));
		const float ours = Quiet::Of(game.ours);
		GameVolume duck(note);
		CHECK(!duck.Busy() && !noted(), "a thread before anything is asked");
		duck.Hold(1);
		CHECK(!duck.Busy());
		// A fade of 0.3 s, without steps.
		const auto hold = [&](float share, int ms, const std::function<void(double)> &look = {}) {
			for (const auto begin = GetTickCount64(); GetTickCount64() - begin < ULONGLONG(ms); Sleep(5)) {
				duck.Hold(share);
				if (look)
					look(double(GetTickCount64() - begin) / 1000);
			}
		};
		// A machine that is busy with something else takes its time.
		const auto reaches = [&](float share, float level) { return Until(15000, [&] { duck.Hold(share); return Near(game.Level(), level); }); };
		// Of two that set the volume within a tenth of a millisecond the later one has it, and nobody can tell what the other
		// wanted. Both wake with the same tick of the clock here. A slider that is dragged sets it many times.
		const auto chooses = [&](float share, float level) {
			for (int i = 0; i < 5; ++i) {
				game.volume->SetMasterVolume(level, nullptr);
				hold(share, 17 + 6 * i);
			}
		};
		float last = game.Level(), step = 0;
		double done = 0;
		hold(.25f, 1000, [&](double t) {
			const float now = game.Level();
			step = std::max(step, std::abs(last - now));
			last = now;
			if (now < .8f - .004f && !noted())
				CHECK(!"turned down before it was written down");
			if (!done && Near(now, .2f))
				done = t;
		});
		printf("  down to %.3f of 0.8 after %.2f s, steps up to %.3f; ours at %.2f\n", game.Level(), done, step, Quiet::Of(game.ours));
		CHECK(reaches(.25f, .2f) && (!done || done > .2) && Near(Quiet::Of(game.ours), ours));
		CHECK(reaches(1, .8f) && Until(5000, [&] { duck.Hold(1); return !noted(); }), "%g in a pause", game.Level());
		game.volume->SetMasterVolume(.6f, nullptr); // between two parts it is the user's own business
		hold(1, 1000);
		CHECK(reaches(.5f, .3f), "%g", game.Level());
		// No frames any more: the game hangs, loads, or is about to end.
		CHECK(Until(15000, [&] { return Near(game.Level(), .6f); }), "%g", game.Level());
		CHECK(reaches(.5f, .3f));
		// The user has the last word, until the performance is over.
		chooses(.5f, .45f);
		CHECK(Until(5000, [&] { duck.Hold(.5f); return !noted(); }) && Near(game.Level(), .45f), "%g", game.Level());
		hold(1, 400);
		hold(.1f, 400);
		CHECK(Near(game.Level(), .45f), "%g", game.Level());
		duck.Release();
		CHECK(Until(10000, [&] { return !duck.Busy(); }) && Near(game.Level(), .45f));
		game.volume->SetMasterVolume(.8f, nullptr);
		// Also in the middle of a fade.
		for (int i = 0; i < 6; ++i) {
			const float chosen = .5f + .04f * float(i);
			CHECK(reaches(1, .8f));
			hold(.25f, 20 + 50 * i);
			chooses(.25f, chosen);
			hold(.25f, 400);
			CHECK(Near(game.Level(), chosen), "%g instead of %g", game.Level(), chosen);
			duck.Release();
			CHECK(Until(10000, [&] { return !duck.Busy(); }) && Near(game.Level(), chosen));
			game.volume->SetMasterVolume(.8f, nullptr);
		}
		CHECK(reaches(.25f, .2f));
		duck.Release();
		CHECK(Until(10000, [&] { return !duck.Busy(); }) && Near(game.Level(), .8f) && !noted(), "%g", game.Level());
		{
			GameVolume gone(note);
			CHECK(Until(15000, [&] { gone.Hold(0); Sleep(5); return Near(game.Level(), 0); }));
		}
		CHECK(Until(10000, [&] { return Near(game.Level(), .8f) && !noted(); }), "given back when its owner goes");
		// Where nothing can be written down nothing is changed.
		GameVolume barred(std::filesystem::path(folder / L"no such folder") / L"note.txt");
		CHECK(Until(10000, [&] { barred.Hold(.25f); return !barred.Problem().empty(); }) && Near(game.Level(), .8f) && barred.Problem().empty());
	}
	// A game that dies in between, and its next start. Each is this program again, so Windows takes them for the same.
	const auto child = [&](const wchar_t *what) {
		wchar_t self[MAX_PATH];
		GetModuleFileNameW(nullptr, self, MAX_PATH);
		std::wstring line = L"\"" + std::wstring(self) + L"\" " + what + L" \"" + note.wstring() + L"\"";
		STARTUPINFOW start{sizeof start};
		PROCESS_INFORMATION process{};
		DWORD code = ~0u;
		if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process))
			return code;
		WaitForSingleObject(process.hProcess, 60000);
		GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		return code;
	};
	CHECK(child(L"dies") == 7 && noted());
	CHECK(child(L"returns") == 0 && !noted());
	game.volume->SetMasterVolume(1, nullptr);
	CHECK(child(L"resets") == 0); // nothing of this test stays in the mixer
	UseAudioDevice(false);
}
static int Dies(const wchar_t *note)
{
	const MediaApartment apartment;
	Quiet game;
	if (!game.volume)
		return 1;
	game.volume->SetMasterVolume(.8f, nullptr);
	GameVolume duck(note);
	if (!Until(40000, [&] { duck.Hold(.25f); return Near(game.Level(), .2f); }))
		return 1;
	Sleep(1000); // Windows takes a moment to remember it
	TerminateProcess(GetCurrentProcess(), 7);
	return 1;
}
static int Returns(const wchar_t *note)
{
	const MediaApartment apartment;
	Quiet game;
	if (!game.volume)
		return 1;
	const float found = game.Level();
	GameVolume duck(note);
	const bool back = Until(40000, [&] { return Near(game.Level(), .8f) && !duck.Busy(); });
	printf("  the next start finds the game at %.2f and puts it back to %.2f\n", found, game.Level());
	return back ? 0 : 2;
}

// Arguments pick parts by name; without any that does, all of them run.
int main(int count, char **names)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	if (count == 3 && !strcmp(names[1], "dies"))
		return Dies(std::filesystem::path(names[2]).c_str());
	if (count == 3 && !strcmp(names[1], "returns"))
		return Returns(std::filesystem::path(names[2]).c_str());
	const MediaApartment apartment;
	if (count == 3 && !strcmp(names[1], "resets")) {
		const Quiet game;
		return !game.volume || FAILED(game.volume->SetMasterVolume(1, nullptr));
	}
	const auto begin = GetTickCount64();
	MFStartup(MF_VERSION);
	SetAudio({});
	{
		const Folder folder;
		const std::pair<const char *, std::function<void()>> parts[] = {
			{"formats", [&] { Formats(folder); }}, {"mixing", [] { Mixing(); }}, {"racing", [] { Racing(); }},
			{"streaming", [&] { Streaming(folder); }}, {"voices", [&] { Voices(folder); }}, {"soundtrack", [&] { Soundtrack(folder); }},
			{"quietly", [&] { Quietly(folder); }}, {"ducking", [&] { Ducking(folder); }}, {"shots", [&] { Shots(folder); }}, {"reloads", [&] { Reloads(folder); }}};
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
	printf(failures ? "FAILED: %d checks\n" : "PASS audio\n", failures);
	return failures != 0;
}
