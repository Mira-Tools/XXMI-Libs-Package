#include "Ground.h"

#include "Features.h"

#include "../unreal/Bridge.h"

#include <algorithm>
#include <mutex>

namespace Mira::Game {
namespace {

struct Questions {
	std::mutex lock;
	std::array<GroundPoint, MostGroundPoints> points;
	std::array<GroundAnswer, MostGroundPoints> answers;
	size_t count = 0;
	double above = 60, below = 120;
	std::atomic<uint64_t> asked = 0; // when somebody last did
	std::atomic<bool> works = false;
};
Questions &questions()
{
	static auto &all = *new Questions;
	return all;
}

constexpr uint64_t Patience = 1000;
constexpr int EachTick = 4;

class Ground final : public Unreal::Feature {
	size_t next = 0;
	int missing = 0;
	bool refused = false, surveyed = false;
	uint32_t done = 0;

	// One line straight down.
	bool Look_(UeEngine &engine, void *character, const GroundPoint &at, double above, double below, GroundAnswer &out)
	{
		constexpr int Visibility = 0; // the first kind of trace, which every project has
		UeCall trace = engine.Library("KismetSystemLibrary", "LineTraceSingle");
		// An actor that asks can be left out itself.
		trace.Set("WorldContextObject", character ? character : engine.World()).Set("bIgnoreSelf", character != nullptr).Set("TraceChannel", Visibility).Set("bTraceComplex", false)
			.Set("Start", UeVector{at.x, at.y, at.z + above}).Set("End", UeVector{at.x, at.y, at.z - below});
		if (!trace.Run())
			return false;
		out = {at, 0, {0, 0, 1}, trace.Flag(), GetTickCount64()};
		if (!out.hit)
			return true;
		const auto hit = trace.Bytes("OutHit");
		UeCall parts = engine.Library("GameplayStatics", "BreakHitResult");
		if (hit.empty() || !parts.Raw("Hit", hit.data(), hit.size()).Run())
			return false;
		const UeVector point = parts.Vector("ImpactPoint"), normal = parts.Vector("ImpactNormal");
		out.height = point.z;
		out.normal = {normal.x, normal.y, normal.z};
		// What starts inside of something, or a wall, is no ground to stand on.
		out.hit = !parts.Flag("bInitialOverlap") && normal.z > .5;
		return true;
	}

public:
	const char *Name() const override { return "ground"; }
	uint32_t IntervalMs() const override
	{
		if (refused)
			return 0;
		if (GetTickCount64() - questions().asked.load(std::memory_order_relaxed) < Patience)
			return 1;
		return surveyed ? 0 : 500;
	}

	void Tick(UeEngine &engine, const Unreal::FeatureTick &) override
	{
		auto &all = questions();
		if (!surveyed) {
			const bool there = engine.Library("KismetSystemLibrary", "LineTraceSingle").Exists() && engine.Library("GameplayStatics", "BreakHitResult").Exists();
			surveyed = there || ++missing > 120;
			refused = surveyed && !there;
			all.works = there;
			return;
		}
		if (GetTickCount64() - all.asked.load() >= Patience)
			return;
		void *const character = engine.Character();
		const Slice slice(200);
		for (int i = 0; i < EachTick && !slice.Used(); ++i) {
			GroundPoint point;
			double above, below;
			size_t index;
			{
				std::lock_guard hold(all.lock);
				if (!all.count)
					return;
				index = next = next >= all.count ? 0 : next;
				++next;
				point = all.points[index];
				above = all.above;
				below = all.below;
			}
			GroundAnswer answer;
			if (!Look_(engine, character, point, above, below, answer)) {
				if (++missing > 125) {
					refused = true;
					all.works = false;
					engine.GetBridge().Log("Game ground: the engine does not answer, so feet stay where they are");
				}
				return;
			}
			++done;
			std::lock_guard hold(all.lock);
			all.answers[index] = answer;
		}
	}

	std::optional<Control::Error> Control(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) override
	{
		out.field("works", questions().works.load()).field("asked", done);
		if (words.empty())
			return Control::Error::None;
		if (words[0] != "test" || words.size() != 1)
			return Control::Error::NotFound;
		// Below the player, to see whether it is where the feet are.
		void *const character = engine.Character();
		UeCall where = engine.Call(character, "K2_GetActorLocation");
		if (!character || !where.Run())
			return Control::Error::Unavailable;
		const UeVector at = where.Vector();
		GroundAnswer answer;
		if (!Look_(engine, character, {at.x, at.y, at.z}, 0, 500, answer))
			return Control::Error::Unsupported;
		out.field("hit", answer.hit).key("below").number(at.z - answer.height, 1).key("slope").number(std::acos(std::clamp(answer.normal.z, -1., 1.)) * 57.29577951308232, 1);
		return Control::Error::None;
	}

	void Stop(UeEngine &, bool) override { questions().works = false; surveyed = false; refused = false; missing = 0; }
	void Describe(std::string &out) const override
	{
		out += surveyed && !refused ? "  found: KismetSystemLibrary.LineTraceSingle, GameplayStatics.BreakHitResult\n" : "  missing: KismetSystemLibrary.LineTraceSingle or GameplayStatics.BreakHitResult\n";
	}
};

}

bool GroundWorks() { return questions().works.load(std::memory_order_relaxed); }

void AskGround(std::span<const GroundPoint> points, double above, double below)
{
	auto &all = questions();
	std::lock_guard hold(all.lock);
	all.count = std::min(points.size(), MostGroundPoints);
	std::copy_n(points.begin(), all.count, all.points.begin());
	all.above = above;
	all.below = below;
	all.asked = GetTickCount64();
}

GroundAnswer ReadGround(size_t index)
{
	auto &all = questions();
	std::lock_guard hold(all.lock);
	return index < all.count ? all.answers[index] : GroundAnswer{};
}

std::unique_ptr<Unreal::Feature> MakeGround() { return std::make_unique<Ground>(); }

}
