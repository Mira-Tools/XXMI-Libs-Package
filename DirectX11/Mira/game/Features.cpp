#include "Features.h"

#include "../Camera.h"

namespace Mira::Game {

static const bool added = [] {
	camera_is_free = [] { return Camera::IsOn(); };
	bool all = true;
	for (auto make : {MakePicture, MakeWeather, MakeEffects, MakeHud, MakeVoice, MakeCloseUp})
		all &= Unreal::AddFeature(make());
	return all & Unreal::AddFeature(MakeGround());
}();

}
