// Which copy of a character a draw belongs to, on made-up frames: SkeletonMatch.h without D3D.
#include <cmath>
#include <iostream>
#include <set>
#include "../../DirectX11/Mira/SkeletonMatch.cpp"

static int failures;
static uint64_t next_address = 0x1000;

static void check(bool ok, const char *what, unsigned frame)
{
	if (!ok && failures++ < 20)
		std::cout << "FAIL " << what << " in frame " << frame << "\n";
}

struct Actor {
	float x;               // where it stands
	float phase;           // of its pose
	std::set<uint64_t> shaders;
	bool still = false;
};

struct Context {
	SkelBones bones;
	float position[3];
};

static SkelBones bones_of(const Actor &a, int component, unsigned frame)
{
	SkelBones b;
	b.n = kSkelMatchBones;
	const float t = a.still ? a.phase : a.phase + frame * 0.1f;
	for (unsigned i = 0; i < b.n; i++) {
		b.t[i * 3] = 10 * std::sin(t + i) + a.phase * 20;
		b.t[i * 3 + 1] = 10 * std::cos(t * 0.7f + i + component);
		b.t[i * 3 + 2] = (float)i;
	}
	return b;
}

static SkelBones read_bones(const void *context) { return static_cast<const Context*>(context)->bones; }
static bool read_position(const void *context, float out[3])
{
	std::copy_n(static_cast<const Context*>(context)->position, 3, out);
	return true;
}

// Draws an actor's components once per shader. Its buffers are new every frame, as the game's are.
static std::set<unsigned> draw(SkelCopyFrames &frames, const Actor &a, unsigned frame, SkelCopyPick *last = nullptr, bool one = false)
{
	std::set<unsigned> slots;
	const uint64_t object = next_address += 0x400;
	uint64_t bones[3];
	for (uint64_t &b : bones)
		b = next_address += 0x400;
	SkelFrameEnd end;
	frames.Begin(frame, end);
	for (uint64_t shader : a.shaders) {
		for (int component = 0; component < 3; component++) {
			Context context{bones_of(a, component, frame), {a.x, 0, 0}};
			SkelCopyDraw d;
			d.key = object;
			d.b4_va = bones[component];
			d.comp = component;
			d.vs = shader;
			d.where = read_position;
			SkelCopyPick pick = frames.Assign(d, read_bones, &context, one);
			slots.insert(pick.slot);
			if (last)
				*last = pick;
		}
	}
	return slots;
}

int main()
{
	const Actor body{0, 0.0f, {1, 2, 3}}, clone{300, 2.0f, {1, 2, 3}}, portrait{0, 4.0f, {9}, true};

	{
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 200; f++)
			check(draw(frames, body, f) == std::set<unsigned>{0}, "one character stays on the ini's skeleton", f);
	}
	{
		// The game does not keep the order of two characters:
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 400; f++) {
			std::set<unsigned> a, b;
			if (f % 3) {
				a = draw(frames, body, f);
				b = draw(frames, clone, f);
			} else {
				b = draw(frames, clone, f);
				a = draw(frames, body, f);
			}
			check(a.size() == 1 && b.size() == 1 && a != b, "two copies on two skeletons", f);
			if (f)
				check(a == std::set<unsigned>{1} && b == std::set<unsigned>{0}, "each copy keeps its skeleton", f);
			check(!frames.Off(), "objects tell the copies apart", f);
		}
	}
	{
		// Doubles in the very same pose, which only the place tells apart:
		const Actor left{-120, 0.0f, {1, 2, 3}}, right{120, 0.0f, {1, 2, 3}};
		SkelCopyFrames frames;
		std::set<unsigned> kept[3];
		for (unsigned f = 0; f < 400; f++) {
			const Actor *const order[] = {&body, &left, &right};
			std::set<unsigned> slots[3];
			for (unsigned i = 0; i < 3; i++)
				slots[(i + f) % 3] = draw(frames, *order[(i + f) % 3], f);
			for (unsigned i = 0; i < 3; i++) {
				check(slots[i].size() == 1 && slots[i] != slots[(i + 1) % 3], "every double on a skeleton of its own", f);
				check(f < 2 || slots[i] == kept[i], "every double keeps its skeleton", f);
				kept[i] = slots[i];
			}
		}
	}
	{
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 300; f++) {
			auto a = draw(frames, body, f);
			if (f < 100 || f > 160)
				check(draw(frames, clone, f) == std::set<unsigned>{1}, "a copy that comes back gets the second skeleton", f);
			check(a == std::set<unsigned>{0}, "the other is not disturbed by it", f);
		}
	}
	{
		// A portrait of the same character, drawn by a shader of its own from another pose:
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 200; f++) {
			auto p = draw(frames, portrait, f), a = draw(frames, body, f);
			check(p != a, "a portrait does not touch the character's skeleton", f);
		}
	}
	{
		// The same bones under another object, an overlay:
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 50; f++) {
			SkelFrameEnd end;
			frames.Begin(f, end);
			const uint64_t bones = next_address += 0x400;
			unsigned slots[2];
			for (unsigned pass = 0; pass < 2; pass++) {
				Context context{bones_of(body, 0, f), {0, 0, 0}};
				SkelCopyDraw d;
				d.key = next_address += 0x400;
				d.b4_va = bones;
				d.vs = 1 + pass;
				slots[pass] = frames.Assign(d, read_bones, &context).slot;
			}
			check(slots[0] == slots[1], "the same bones are the same copy", f);
		}
	}
	{
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 50; f++) {
			SkelCopyPick a, b;
			draw(frames, body, f, &a, true);
			draw(frames, clone, f, &b, true);
			if (f > 1)
				check(a.one && b.one && a.src == b.src, "one skeleton for all on request", f);
		}
	}
	{
		// Without any bones the objects still tell copies apart within a frame:
		SkelCopyFrames frames;
		for (unsigned f = 0; f < 50; f++) {
			SkelFrameEnd end;
			frames.Begin(f, end);
			SkelCopyDraw d;
			d.vs = 1;
			d.key = 0x10;
			d.b4_va = 0x20;
			auto none = [](const void*) { return SkelBones(); };
			unsigned a = frames.Assign(d, none, nullptr).slot;
			d.key = 0x30;
			d.b4_va = 0x40;
			check(a != frames.Assign(d, none, nullptr).slot, "objects alone", f);
		}
	}

	if (!failures)
		std::cout << "PASS skeleton matching\n";
	return failures != 0;
}
