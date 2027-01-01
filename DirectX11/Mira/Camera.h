#pragma once
#include "CameraMath.h"
#include <atomic>
#include <cstddef>
#include <string>

// The camera of the picture, moved without the game: its View constants are
// written again on their way to the graphics card. See qaqr/docs/camera.md.
namespace Mira::Camera {
// Everything below is idle, and the hooks have nothing to do, while this is
// false: always so without mira-camera.ini and without a Source.
extern std::atomic<bool> watching;
inline bool Watching() {return watching.load(std::memory_order_relaxed);}
// Whether constants of this many bytes may be worth a Patch now.
bool Wants(size_t bytes);

// Once per Present, on the thread that presents, before a reload is done.
// The size is that of the window's picture, 0 when unknown.
void Frame(bool reload,unsigned width,unsigned height);

enum class Kind {None,View,Carried,Ours,Unknown};
// Constants on their way to the graphics card, after the game filled them and
// before anything reads them. On Direct3D 12 that is before the command list
// that uses them reaches ExecuteCommandLists. Changes them in place where they
// hold the main camera; every other byte stays. Memory that is slow to read
// back is read once, forwards. Threads may call this side by side.
//   View     written for the shown camera
//   Carried  other constants with a matrix worked out from the camera
//   Ours     written before and handed in again
//   Unknown  a camera, but not the main one, or not understood yet
Kind Patch(void *constants,size_t bytes);

// A camera that another module plays, such as a MikuMikuDance motion.
// Called once per frame of the main view, on the thread that hands over the
// constants; must not call back into this module.
struct Source {
	// The pose to show, in metres (CameraMath.h). False leaves the view alone.
	virtual bool Sample(const WorldPose &game,WorldPose &out)=0;
	// Where the main character stands, when known. The free camera follows it
	// and the shots go around it.
	virtual bool Subject(Place &feet) {(void)feet;return false;}
	// What the picture shows in the end, whoever led it.
	virtual void Shown(const WorldPose &pose) {(void)pose;}
protected:
	~Source()=default;
};
// Null takes it away; once this returns, the old one is not called again.
// The free camera goes before the source while it is on.
void SetSource(Source *source);

// The free camera flies and wants the keys, the mouse and the gamepad for
// itself. This module cannot take them from the game: whoever can asks for
// this once a frame, and gives them back as soon as it is Nothing, which it is
// while another program has the keyboard. The settings may leave the game some.
Take Takes();
// What the mouse did that the game does not get to know: counts, right and
// towards the user positive, and wheel notches away from the user.
void AddMouse(float right,float down,float wheel);
// The free camera is on, if only at rest.
bool IsOn();

// The game dissolves a character that its camera comes close to. Watched: the
// settings want that gone at some time, so what it takes is to be prepared;
// Cleared: now. Whoever changes the shaders says how many of them it did, and
// how many have it and were left.
enum class Fade : unsigned char {Game,Watched,Cleared};
Fade FadeWanted();
void ReportFade(unsigned cleared,unsigned left);

// The characters on screen are to stand still in the pose they have, until this
// is false again: with the camera off or at rest at the latest.
bool HoldsPose();

// What the keys do, for a tool. Needs mira-camera.ini, but no key in it. Done
// means that it happens with the next frame; the status tells what came of it.
enum class Action {On,Off,Hold,Resume,Reset,PathAdd,PathPlay,PathClear,PathSave,PathLoad,Shot,Around,PoseHold,PoseRelease};
enum class Answer {
	Done,
	Disabled, // no settings file, or enabled=off in it
	NotReady, // the View constants are not understood yet, see Status::missing
	NotOn,    // the free camera is off, or rests
};
Answer Act(Action action);
// The lens, as fov and fov_offset set it, until the settings are read again.
// 0 leaves it to the game. Values outside the limits of the file are bent to them.
Answer SetLens(float fov,float offset);

struct Status {
	bool enabled{};    // the settings allow it
	bool ready{};      // the View constants are understood
	bool on{},held{},playing{},outside{};
	bool input{};      // it asks for the input, see Takes
	bool pose{};       // the characters stand still, see HoldsPose
	float away{},turned{},fov{}; // metres and degrees from the game's camera; vertical degrees
	// The view looks where the game's camera does not, so things are missing there.
	bool beyond{};
	unsigned keyframes{};
	unsigned long long views{},carried{},unknown{};
	float cost{};      // microseconds for one View, on average
	Fade fade{};
	unsigned fadeCleared{},fadeLeft{}; // as ReportFade was told last
	std::string missing; // while not ready: what is still to be seen, or not there
};
Status GetStatus();
}
