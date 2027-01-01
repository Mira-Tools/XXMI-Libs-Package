#pragma once
#include "CameraMath.h"
#include "CameraPad.h"
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// mira-camera.ini and mira-camera-path.txt. The keys are those of EFMR's
// efmr-camera.ini where the two cameras do the same thing.
namespace Mira::Camera {
enum Key : unsigned {Forward,Back,Left,Right,Up,Down,RollLeft,RollRight,TurnLeft,TurnRight,TurnUp,TurnDown,
	ZoomIn,ZoomOut,Fast,Slow,Reset,Hold,Toggle,PathAdd,PathPlay,PathClear,PathSave,PathLoad,ShotKey,
	FreezePose,Around,KeyCount};
inline constexpr std::string_view keyNames[KeyCount]={"forward","back","left","right","up","down","roll_left","roll_right",
	"turn_left","turn_right","turn_up","turn_down","zoom_in","zoom_out","fast","slow","reset","hold","toggle",
	"path_add","path_play","path_clear","path_save","path_load","shot_key","freeze_pose","around"};
// Bound only with path=on.
inline constexpr Key pathKeys[]={PathAdd,PathPlay,PathClear,PathSave,PathLoad};

// When characters stay whole though the camera comes close to them.
enum class NoFade : unsigned char {Off,Camera,Always};

struct Settings {
	bool enabled=true;
	// What the game does without while the free camera flies.
	Take take=Take::Everything;
	// Virtual-key code per Key, 0 when unbound.
	std::array<int,KeyCount> keys{};
	// The gamepad flies the camera, and its chord switches it.
	bool pad{},padToggle=true;
	Pad::Bindings buttons;
	Speeds speeds;
	// The free view turns as the game's camera does.
	bool turnWithGame=true;
	// The free camera keeps its distance to the character.
	bool follow{};
	// Vertical field of view in degrees, 0 to leave it to the game, and degrees on top.
	float fov{},fovOffset{};
	// The game dissolves characters near its camera.
	NoFade noFade{};
	// How far the picture trails the controls, from 0 (not at all) to 1.
	float smoothing{};
	// How much a hand seems to hold the camera, from 0 (not at all) to 1.
	float shake{};
	// Metres and degrees from the game's camera, 0 without a limit.
	float maxDistance=8,maxTurn{};
	bool path{},pathLoop{},pathEase=true;
	// Loaded keyframes start from the present view instead of their own place.
	bool pathHere{};
	float pathSegment=3;
	bool dollyZoom{};
	float pathSubjectDistance=5,pathTargetFov=35;
	// Speed in degrees or metres per second, 0 for the default of its kind;
	// seconds, 0 until stopped; the height above the character's feet, and how
	// far ahead the subject is when no module knows the character's place.
	ShotKind shot{};
	float shotSpeed{},shotSeconds{},shotHeight=1.2f,subjectDistance=4;
	float shot_speed() const {return shotSpeed?shotSpeed:shot==ShotKind::Orbit?15.f:0.5f;}
	Settings();
	bool free_camera() const {return enabled && (keys[Toggle] || (pad && padToggle));}
	bool lens() const {return enabled && (fov || fovOffset);}
};
// The settings, or what is wrong with them.
std::optional<Settings> parse_settings(std::string_view text,std::string &error);

// One keyframe per line: position, rotation and vertical field of view. Also
// reads BE_CAMERA_PATH 1, which holds the same rows below its header.
std::string format_path(std::span<const WorldPose> keys);
std::optional<std::vector<WorldPose>> parse_path(std::string_view text);
}
