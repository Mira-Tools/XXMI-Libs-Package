#include "Stage.h"

#include "Camera.h"
#include "stage/director.h"

namespace Mira {
namespace {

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
};

}

void StageLeads(bool on)
{
	static PerformanceCamera camera;
	static bool leads = false;

	// As long as the stage is on, not only while a camera plays: how the game keeps its own has to be learnt before.
	if (leads == on || (on && !Stage()))
		return;
	leads = on;
	Camera::SetSource(on ? &camera : nullptr);
}

}
