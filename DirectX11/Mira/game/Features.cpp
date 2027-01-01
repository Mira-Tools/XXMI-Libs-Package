#include "Features.h"

#include "../Camera.h"

#include "vkeys.h"

namespace Mira::Game {

static const bool added = [] {
	camera_is_free = [] { return Camera::IsOn(); };
	key_named = [](std::string_view name) {
		const int key = ParseVKey(std::wstring(name.begin(), name.end()).c_str());
		return key > 0 && key < 256 ? key : 0;
	};
	bool all = true;
	for (auto make : {MakePicture, MakeWeather, MakeEffects, MakeHud, MakeVoice, MakeCloseUp, MakeGuests})
		all &= Unreal::AddFeature(make());
	return all & Unreal::AddFeature(MakeGround());
}();

}
