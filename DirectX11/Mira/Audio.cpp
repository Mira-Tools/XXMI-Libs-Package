#include "Audio.h"
#include "AudioDecode.h"
#include "AudioOutput.h"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <mutex>
#include <tuple>
#include <unordered_map>

namespace Mira {
std::atomic<bool> media_in_use{};

namespace {
constexpr int64_t lease = 250;        // milliseconds a followed sound outlives the last Follow()
constexpr float quiet = .35f;         // of music under a voice
constexpr double tolerance = .08;     // seconds a followed sound may be off
constexpr size_t idle_bytes = 32u << 20; // samples kept for sounds that are not playing

int64_t Ticks() { return int64_t(GetTickCount64()); }

// A file, known by path and time of change, and its samples while they are needed.
struct SoundFile {
	enum class State { Unread, Reading, Ready, Long, Failed };
	std::wstring path;
	uint64_t written{}, size{};
	State state = State::Unread;
	std::shared_ptr<AudioClip> clip;
	std::string error;
	bool stream{};    // never read whole
	double seconds{};
	int64_t last_used{};
};
}

struct Sound::State {
	std::shared_ptr<SoundFile> file;
	int voice = -1;
	uint32_t start{};
	AudioOrder order;                    // as last sent
	std::shared_ptr<AudioSource> source; // what order plays
	std::shared_ptr<AudioStream> stream; // the same, for long sounds
	int64_t begun{};
	bool reported{}, paused{}, finished{};
	float gain = 1;                      // as asked for; order has it after ducking
	struct { bool any{}, loop{}; double from{}; float gain{}, speed{1}; int64_t until{}; } waiting; // for the samples
	double followed = NAN;               // the time last asked for
};

struct AudioBank {
	using Lock = std::unique_lock<std::mutex>;
	std::mutex guard;
	std::condition_variable work;
	AudioMixer mixer;
	AudioOutput output{mixer};
	AudioSettings settings;
	std::unordered_map<std::wstring, std::shared_ptr<SoundFile>> files;
	std::vector<Sound *> sounds;
	std::array<Sound *, AudioMixer::voices> owners{};
	std::vector<std::shared_ptr<AudioSource>> retired;
	std::vector<std::shared_ptr<AudioStream>> streams;
	std::deque<std::shared_ptr<SoundFile>> jobs;
	uint32_t starts{};
	std::atomic<uint32_t> failures{};
	int64_t swept{}, ducked{};
	float low = 1;  // what is left of music
	bool audible_before{true};
	bool ducking{}; // there are sounds that turn music down
	bool reading{}; // the decoding thread exists
	bool hurry{};   // and has something new to look at

	// Never destroyed: its threads can outlast the end of the process' normal life.
	static AudioBank &Get()
	{
		static AudioBank &bank = *new AudioBank;
		return bank;
	}
	void Hire(); // starts or wakes the decoding thread
	void Decode();
	void Begin(Sound &sound, double from, float gain, bool loop, float speed, int64_t until);
	void Ask(Sound &sound, double from, float gain, bool loop, float speed, int64_t until);
	void Halt(Sound &sound);
	void Retire(std::shared_ptr<AudioSource> &source); // frees it once the mixer has let go
	void Send(Sound &sound) { mixer.Send(uint32_t(sound.state->voice), sound.state->order); }
	bool Playing(const Sound &sound) const;
	double Heard(const Sound &sound) const;
	void Frame(bool audible);
	void Duck(int64_t now);
	float Left(const Sound &sound, float gain) const { return sound.defaults.music ? gain * low : gain; }
};

void AudioBank::Hire()
{
	hurry = true;
	if (!reading)
		reading = StartMediaThread([this] { Decode(); });
	work.notify_one();
}

void AudioBank::Decode()
{
	const MediaApartment apartment;
	std::vector<std::shared_ptr<AudioStream>> feeding;
	const auto feed = [&] {
		feeding.clear();
		{
			Lock lock(guard);
			feeding = streams;
		}
		for (auto &stream : feeding)
			stream->Fill();
	};
	Lock lock(guard);
	for (;;) {
		const bool told = work.wait_for(lock, std::chrono::milliseconds(streams.empty() ? 10000 : 120),
			[&] { return hurry || !jobs.empty(); });
		if (!told && streams.empty()) {
			reading = false;
			return;
		}
		hurry = false;
		std::shared_ptr<SoundFile> file;
		if (!jobs.empty()) {
			file = std::move(jobs.front());
			jobs.pop_front();
		}
		lock.unlock();
		feed();
		// Whoever let go of a stream left closing its file to this thread.
		feeding.clear();
		std::shared_ptr<AudioClip> clip;
		std::string error;
		double seconds = 0;
		if (file) {
			try {
				if (file->stream)
					seconds = AudioReader(file->path).seconds;
				else
					clip = DecodeClip(file->path, &seconds, feed);
			} catch (const std::exception &e) {
				error = e.what();
			}
			feeding.clear();
		}
		std::vector<std::shared_ptr<AudioStream>> closed;
		lock.lock();
		for (size_t i = streams.size(); i--;)
			if (streams[i].use_count() == 1) {
				closed.push_back(std::move(streams[i]));
				streams.erase(streams.begin() + ptrdiff_t(i));
			}
		if (file) {
			file->clip = std::move(clip);
			file->seconds = seconds;
			file->error = std::move(error);
			failures += !file->error.empty();
			file->state = !file->error.empty() ? SoundFile::State::Failed : file->clip ? SoundFile::State::Ready : SoundFile::State::Long;
			file->last_used = Ticks();
			for (Sound *sound : sounds) {
				Sound::State &s = *sound->state;
				if (s.file != file || !s.waiting.any)
					continue;
				s.waiting.any = false;
				if (s.waiting.until > Ticks())
					Begin(*sound, s.waiting.from, s.waiting.gain, s.waiting.loop, s.waiting.speed, s.waiting.until);
			}
		}
		if (!closed.empty()) {
			lock.unlock();
			closed.clear();
			lock.lock();
		}
	}
}

// Starts the sound now if its samples are there, or as soon as they are.
void AudioBank::Ask(Sound &sound, double from, float gain, bool loop, float speed, int64_t until)
{
	Sound::State &s = *sound.state;
	if (!settings.enabled)
		return;
	switch (s.file->state) {
	case SoundFile::State::Unread:
		s.file->state = SoundFile::State::Reading;
		jobs.push_back(s.file);
		Hire();
		[[fallthrough]];
	case SoundFile::State::Reading:
		s.waiting = {true, loop, from, gain, speed, until};
		break;
	case SoundFile::State::Ready:
	case SoundFile::State::Long:
		Begin(sound, from, gain, loop, speed, until);
		break;
	case SoundFile::State::Failed:
		break;
	}
}

void AudioBank::Begin(Sound &sound, double from, float gain, bool loop, float speed, int64_t until)
{
	Sound::State &s = *sound.state;
	const double seconds = s.file->seconds;
	from = std::max(from, 0.);
	if (seconds > 0 && from >= seconds) {
		if (!loop) {
			s.finished = true;
			return Halt(sound);
		}
		from = std::fmod(from, seconds);
	}
	if (s.voice < 0) {
		int chosen = -1;
		for (int v = 0; v < int(owners.size()) && chosen < 0; ++v)
			if (!owners[v] || !Playing(*owners[v]))
				chosen = v;
		if (chosen < 0) {
			// Something that ends by itself is missed less than a loop.
			const auto age = [](const Sound *a) { return std::tuple(!!a->state->stream, a->state->order.loop, a->state->begun); };
			const auto older = [&](const Sound *a, const Sound *b) { return age(a) < age(b); };
			chosen = int(std::min_element(owners.begin(), owners.end(), older) - owners.begin());
		}
		if (owners[chosen])
			Halt(*owners[chosen]);
		owners[chosen] = &sound;
		s.voice = chosen;
	}
	Retire(s.source);
	s.stream.reset();
	s.order = {};
	if (s.file->state == SoundFile::State::Long) {
		// Opening the file takes time that a followed sound has to make up for.
		s.stream = std::make_shared<AudioStream>(s.file->path, from, loop, until == INT64_MAX ? 0 : speed);
		streams.push_back(s.stream);
		s.source = s.stream;
		Hire();
	} else {
		s.source = s.file->clip;
		s.order.from = std::floor(from * AudioMixer::rate);
		s.order.loop = loop;
	}
	s.order.source = s.source.get();
	s.order.start = s.start = ++starts ? starts : ++starts;
	s.gain = gain;
	s.order.gain = Left(sound, gain);
	s.order.speed = speed;
	s.order.paused = s.paused;
	s.order.until = until;
	s.finished = false;
	s.begun = s.file->last_used = Ticks();
	Send(sound);
	output.Wake();
}

void AudioBank::Retire(std::shared_ptr<AudioSource> &source)
{
	if (source && std::find(retired.begin(), retired.end(), source) == retired.end())
		retired.push_back(source);
	source.reset();
}

// Gives the voice back. The mixer fades out what it was playing.
void AudioBank::Halt(Sound &sound)
{
	Sound::State &s = *sound.state;
	s.waiting.any = false;
	if (s.voice < 0)
		return;
	s.order.source = nullptr;
	Send(sound);
	owners[size_t(s.voice)] = nullptr;
	s.voice = -1;
	Retire(s.source);
	s.stream.reset();
}

bool AudioBank::Playing(const Sound &sound) const
{
	const Sound::State &s = *sound.state;
	if (s.voice < 0)
		return false;
	const auto heard = mixer.Heard(uint32_t(s.voice));
	return heard.start != s.start || heard.live;
}

double AudioBank::Heard(const Sound &sound) const
{
	const Sound::State &s = *sound.state;
	if (s.waiting.any)
		return std::max(s.waiting.from, 0.);
	if (!Playing(sound))
		return -1;
	// The mixer tells its place once for every block; the clock has gone on since.
	AudioMixer::Report heard;
	int64_t stamp;
	int tries = 0;
	do {
		stamp = output.mixed;
		heard = mixer.Heard(uint32_t(s.voice));
	} while (stamp != output.mixed && ++tries < 4);
	LARGE_INTEGER now, second;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&second);
	const bool held = s.order.paused || s.order.speed <= 0;
	const double since = held ? 0 : std::clamp(double(now.QuadPart - stamp) / double(second.QuadPart), 0., .05);
	const double latency = output.latency, seconds = s.file->seconds, from = s.order.from / AudioMixer::rate;
	double at = from;
	if (heard.start == s.start)
		at = heard.at / AudioMixer::rate + (since - (held ? 0 : latency)) * s.order.speed;
	// What was played before it is not part of it.
	if (double(Ticks() - s.begun) < latency * 1000 + 20)
		at = std::max(at, from);
	if (s.stream)
		at = std::max(at, 0.) + s.stream->origin;
	if (seconds > 0 && (s.stream ? s.stream->loop.load() : s.order.loop)) {
		at = std::fmod(at, seconds);
		if (at < 0)
			at += seconds;
	}
	return std::max(at, 0.);
}

// Music steps back quickly and returns slowly.
void AudioBank::Duck(int64_t now)
{
	const bool wanted = std::any_of(owners.begin(), owners.end(), [&](const Sound *owner) { return owner && owner->defaults.ducks && !owner->state->paused && Playing(*owner); });
	const float passed = float(std::clamp<int64_t>(now - ducked, 0, 100)) / 1000;
	ducked = now;
	const float next = wanted ? std::max(low - passed * (1 - quiet) / .12f, quiet) : std::min(low + passed * (1 - quiet) / .5f, 1.f);
	if (next == low)
		return;
	low = next;
	for (Sound *owner : owners)
		if (owner && owner->defaults.music) {
			owner->state->order.gain = Left(*owner, owner->state->gain);
			Send(*owner);
		}
}

void AudioBank::Frame(bool audible)
{
	const int64_t now = Ticks();
	bool playing = false;
	for (Sound *owner : owners) {
		if (!owner)
			continue;
		if (Playing(*owner)) {
			playing = true;
			owner->state->file->last_used = now;
		} else {
			owner->state->finished = true;
			Halt(*owner);
		}
	}
	if (playing && audible && !settings.in_background) {
		DWORD process = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &process);
		audible = process == GetCurrentProcessId();
	}
	mixer.Volume(audible && settings.enabled ? settings.volume : 0);
	std::erase_if(retired, [&](const auto &source) { return !mixer.Holds(source.get()); });

	// Samples of files no section names any more go at once, of silent ones when they add up.
	size_t idle = 0;
	SoundFile *oldest = nullptr;
	for (auto file = files.begin(); file != files.end();) {
		if (file->second.use_count() == 1) {
			file = files.erase(file);
			continue;
		}
		SoundFile &f = *file->second;
		if (f.clip && f.clip.use_count() == 1 && now - f.last_used > 1000) {
			idle += f.clip->Bytes();
			if (!oldest || f.last_used < oldest->last_used)
				oldest = &f;
		}
		++file;
	}
	if (idle > idle_bytes) {
		oldest->clip.reset();
		oldest->state = SoundFile::State::Unread;
	}
}

Sound::Sound(SoundOptions options) : defaults(std::move(options)), state(std::make_unique<State>())
{
	std::wstring key(defaults.path);
	for (wchar_t &c : key)
		c = wchar_t(std::towlower(c));
	if (defaults.stream)
		key += L'|'; // not a character of any path
	WIN32_FILE_ATTRIBUTE_DATA found{};
	GetFileAttributesExW(defaults.path.c_str(), GetFileExInfoStandard, &found);
	const uint64_t written = uint64_t(found.ftLastWriteTime.dwHighDateTime) << 32 | found.ftLastWriteTime.dwLowDateTime;
	const uint64_t size = uint64_t(found.nFileSizeHigh) << 32 | found.nFileSizeLow;
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	auto &file = bank.files[key];
	// Another file by the same name leaves the old one to the sounds that still play it.
	if (!file || file->written != written || file->size != size || file->state == SoundFile::State::Failed) {
		file = std::make_shared<SoundFile>();
		file->path = defaults.path;
		file->written = written;
		file->size = size;
		file->stream = defaults.stream;
	}
	state->file = file;
	bank.ducking |= defaults.ducks;
	bank.sounds.push_back(this);
	media_in_use = true;
}

Sound::~Sound()
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	bank.Halt(*this);
	std::erase(bank.sounds, this);
	if (defaults.ducks)
		bank.ducking = std::any_of(bank.sounds.begin(), bank.sounds.end(), [](const Sound *other) { return other->defaults.ducks; });
}

void Sound::Play(float gain, bool loop, double offset, float speed)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->followed = NAN;
	state->paused = state->finished = false;
	bank.Ask(*this, offset, gain, loop, speed, INT64_MAX);
}

void Sound::Stop()
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->finished = false;
	bank.Halt(*this);
}

void Sound::Pause(bool value)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	if (std::exchange(state->paused, value) == value || state->voice < 0)
		return;
	state->order.paused = value;
	bank.Send(*this);
}

void Sound::Gain(float value)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->waiting.gain = value;
	if (state->voice < 0 || state->gain == value)
		return;
	state->gain = value;
	state->order.gain = bank.Left(*this, value);
	bank.Send(*this);
}

void Sound::Loop(bool value)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->waiting.loop = value;
	if (state->stream) {
		state->stream->loop = value;
	} else if (state->voice >= 0 && state->order.loop != value) {
		state->order.loop = value;
		bank.Send(*this);
	}
}

void Sound::Speed(float value)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->waiting.speed = value;
	if (state->voice < 0 || state->order.speed == value)
		return;
	state->order.speed = value;
	bank.Send(*this);
}

void Sound::Seek(double seconds)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	state->waiting.from = seconds;
	if (bank.Playing(*this))
		bank.Begin(*this, seconds, state->gain, state->stream ? state->stream->loop.load() : state->order.loop,
			state->order.speed, state->order.until);
}

void Sound::Follow(double seconds, float gain, bool loop, float speed)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	State &s = *state;
	// A time that stands still is a pause: the lease runs out and the voice fades.
	if (seconds == s.followed)
		return;
	s.followed = seconds;
	s.paused = s.order.paused = false;
	const int64_t until = Ticks() + lease;
	const double length = s.file->seconds;
	if (!loop && (seconds < 0 || (length > 0 && seconds >= length)))
		return bank.Halt(*this);
	if (loop && length > 0) {
		seconds = std::fmod(seconds, length);
		if (seconds < 0)
			seconds += length;
	}
	const double latency = bank.output.latency * speed;
	if (s.waiting.any || !bank.Playing(*this)) {
		if (loop || length <= 0 || seconds + latency < length)
			bank.Ask(*this, std::max(seconds + latency, 0.), gain, loop, speed, until);
		return;
	}
	double off = seconds - bank.Heard(*this);
	if (loop && length > 0)
		off -= length * std::round(off / length);
	// A voice the mixer has not picked up yet cannot be judged.
	const auto heard = bank.mixer.Heard(uint32_t(s.voice));
	const bool settled = heard.start == s.start && Ticks() - s.begun > lease;
	if (std::abs(off) > (settled ? tolerance : tolerance + latency + .3))
		return bank.Begin(*this, seconds + latency, gain, loop, speed, until);
	s.gain = gain;
	s.order.gain = bank.Left(*this, gain);
	s.order.speed = speed;
	s.order.until = until;
	if (s.stream)
		s.stream->loop = loop;
	else
		s.order.loop = loop;
	bank.Send(*this);
}

double Sound::Position() const
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	return bank.Heard(*this);
}

SoundNow Sound::Now() const
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	const State &s = *state;
	SoundNow now;
	now.length = s.file->seconds;
	now.error = bank.settings.enabled ? s.file->error : "sounds are turned off in mira-media.ini";
	now.finished = s.finished;
	if (s.voice < 0)
		return now;
	const auto heard = bank.mixer.Heard(uint32_t(s.voice));
	if (heard.start != s.start)
		return now;
	now.finished = !heard.live;
	now.running = heard.live && heard.at > s.order.from;
	now.position = now.running ? bank.Heard(*this) : now.finished ? now.length : 0;
	return now;
}

std::string Sound::Error()
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	if (state->file->error.empty() || std::exchange(state->reported, true))
		return {};
	return state->file->error;
}

void SetAudio(const AudioSettings &settings)
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	bank.settings = settings;
}

void AudioFrame(bool audible)
{
	AudioBank &bank = AudioBank::Get();
	const int64_t now = Ticks();
	if (bank.low < 1 || (bank.ducking && now - bank.ducked >= 10)) {
		std::lock_guard lock(bank.guard);
		bank.Duck(now);
	}
	if (audible == bank.audible_before && now - bank.swept < 50)
		return;
	bank.audible_before = audible;
	bank.swept = now;
	std::lock_guard lock(bank.guard);
	bank.Frame(audible);
}

uint32_t AudioFailures()
{
	return AudioBank::Get().failures.load(std::memory_order_relaxed);
}

std::string AudioError()
{
	return AudioBank::Get().output.Error();
}

AudioCounts CountAudio()
{
	AudioBank &bank = AudioBank::Get();
	std::lock_guard lock(bank.guard);
	AudioCounts counts;
	for (const auto &file : bank.files)
		if (file.second->clip) {
			++counts.files;
			counts.bytes += file.second->clip->Bytes();
		}
	for (const Sound *owner : bank.owners)
		counts.voices += owner && bank.Playing(*owner);
	counts.sounds = uint32_t(bank.sounds.size());
	counts.streams = uint32_t(bank.streams.size());
	counts.retired = uint32_t(bank.retired.size());
	counts.output_thread = bank.output.thread;
	counts.opened = bank.output.opened;
	counts.blocks = bank.output.blocks;
	return counts;
}

void UseAudioDevice(bool use)
{
	AudioBank::Get().output.use_device = use;
}
}
