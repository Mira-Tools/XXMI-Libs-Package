#include "Stage.h"

#include <windows.h>

#include "Animation.h"
#include "Camera.h"
#include "stage/director.h"

namespace Mira {
namespace {

// The camera that the picture was last seen through.
struct Lens {
	std::mutex guard;
	Camera::WorldPose pose;
	ULONGLONG seen = 0;
} lens;

// What the cursor points at. Not while the game keeps it for its camera: then it is hidden.
bool Point(mira::stage::Sight &out)
{
	CURSORINFO cursor{sizeof cursor};
	RECT area;
	const HWND window = GetForegroundWindow();
	if (!GetCursorInfo(&cursor) || !(cursor.flags & CURSOR_SHOWING) || !window || !GetClientRect(window, &area) ||
	    !ScreenToClient(window, &cursor.ptScreenPos) || !PtInRect(&area, cursor.ptScreenPos))
		return false;
	Camera::WorldPose pose;
	{
		std::lock_guard lock(lens.guard);
		if (!lens.seen || GetTickCount64() - lens.seen > 500)
			return false;
		pose = lens.pose;
	}
	using mira::math::Quat;
	using mira::math::Vec3;
	const float tall = std::tan(pose.fov * mira::math::pi / 360), wide = tall * float(area.right) / float(area.bottom);
	const float x = (2 * (float(cursor.ptScreenPos.x) + .5f) / float(area.right) - 1) * wide;
	const float y = (1 - 2 * (float(cursor.ptScreenPos.y) + .5f) / float(area.bottom)) * tall;
	const Quat turn{pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w};
	// The module counts metres with X right, Y up and Z ahead, which are Y, Z and X of the world.
	const auto world = [&](Vec3 v) {
		v = mira::math::rotate(turn, v);
		return Vec3{v.z, v.x, v.y};
	};
	out.origin = {float(pose.position.z * 100), float(pose.position.x * 100), float(pose.position.y * 100)};
	out.direction = world(Vec3{x, y, 1} * (1 / std::sqrt(x * x + y * y + 1)));
	out.ahead = world({0, 0, 1});
	return true;
}

// The camera of a performance, in the terms of Mira/Camera.h. Both count metres with X right, Y up and Z ahead.
struct PerformanceCamera final : Camera::Source {
	bool Sample(const Camera::WorldPose &, Camera::WorldPose &out) override
	{
		const auto view = Stage()->view();
		if (!view.playing || !view.placed)
			return false;
		const auto pose = mira::stage::to_metres(mira::stage::to_world(view));
		out.position = {pose.position.x, pose.position.y, pose.position.z};
		out.rotation = {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w};
		out.fov = pose.fov;
		return true;
	}
	bool Subject(Camera::Place &feet) override
	{
		const auto view = Stage()->view();
		if (!view.playing || !view.placed)
			return false;
		feet = {view.origin.y / 100, view.origin.z / 100, view.origin.x / 100};
		return true;
	}
	void Shown(const Camera::WorldPose &pose) override
	{
		std::lock_guard lock(lens.guard);
		lens.pose = pose;
		lens.seen = GetTickCount64();
	}
};

}

Performed StageNow()
{
	double time = 0;
	const auto *stage = Stage();
	const auto *show = stage ? stage->performing(time) : nullptr;
	return show ? Performed{true, time, show->length, show->set.id} : Performed{};
}

void StageLeads(bool on)
{
	static PerformanceCamera camera;
	static bool leads = false, known = false, posed = false;
	static unsigned asked = 0;

	if (Stage() && posed != Camera::HoldsPose())
		Stage()->hold(posed = !posed);
	// How the game keeps its camera has to be learnt before a performance begins. After that it costs something to
	// look at, and is only needed while one plays.
	if (on && Stage() && !Stage()->playing()) {
		if (!known && ++asked % 64 == 0)
			known = Camera::GetStatus().ready;
		on = !known;
	}
	if (leads == on || (on && !Stage()))
		return;
	leads = on;
	if (on)
		Stage()->sight = Point;
	Camera::SetSource(on ? &camera : nullptr);
}

}
