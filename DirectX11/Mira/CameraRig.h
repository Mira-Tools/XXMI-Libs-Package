#pragma once
#include "CameraSettings.h"
#include "CameraView.h"

// What the shown camera does each frame: flies, rests, follows a path, a shot
// or another module's camera, and never leaves the game's by more than allowed.
namespace Mira::Camera {
WorldPose from_unreal(const Eye &eye);
// The place, direction and field of view of pose. The rest of the lens and the
// shape of the picture stay those of game.
Eye to_unreal(const WorldPose &pose,const Eye &game);

// One frame of the controls, as read at Present.
struct Buttons {
	Input input;
	unsigned switches{}; // Switch bits held now
	bool away{};         // another program has the keyboard
	bool reset{},pathAdd{},pathPlay{},pathClear{},pathSave{},pathLoad{},shot{},pose{},around{}; // held now
};

class Rig {
public:
	enum class Notice {None,Added,Full,Cleared,Playing,Stopped,Finished,OutOfRange,ShotOn,ShotOff,Empty};
	const Settings *settings{};
	// Switches at once; the camera itself starts with the next frame of the
	// main view. Returns Event bits.
	unsigned switched(const Buttons &b,unsigned asked=0);
	unsigned stop();
	bool on() const {return mode.on;}
	bool held() const {return mode.held;}
	bool playing() const {return path.playing || shot.playing;}
	// It goes by the keys, the mouse and the gamepad.
	bool driving() const {return mode.driving();}
	size_t keyframes() const {return path.keys.size();}
	std::vector<WorldPose> keys() const;
	bool load(std::vector<WorldPose> keys);

	struct Scene {
		WorldPose game;
		// The pose of another module's camera, and the feet of the main character.
		const WorldPose *outside{};
		const Place *subject{};
		float dt{};
	};
	// The pose to show. edges: buttons that went down since the last frame.
	WorldPose step(const Scene &scene,const Buttons &b,const Buttons &edges);
	Notice notice{};
	// Metres and degrees from the game's camera in the last frame.
	float away{},turned{};
private:
	Mode mode;
	Free free;
	Smooth smooth;
	Path path;
	Shot shot;
	Sway sway;
	// The controls work in metres from here, so that they stay exact far out.
	Place origin{};
	bool starting{};
	Vec3 lastGame{};
	Angles lastTurn{};
	std::optional<Vec3> lastSubject;
	float lastAway{},lastTurned{};
	void begin(const WorldPose &from);
	Pose local(const WorldPose &p) const {return {between(origin,p.position),p.rotation,p.fov};}
	WorldPose world(const Pose &p) const {return {origin+p.position,p.rotation,p.fov};}
	void play_path();
};
}
