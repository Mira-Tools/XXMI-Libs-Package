#pragma once
#include "CameraMath.h"
#include <array>
#include <cstdint>
#include <string_view>

// Gamepad bindings of the free camera. Taken from EFMR's src/game/camera_pad.h
// (https://github.com/Mira-Tools/EFMR), MIT License, Copyright (c) 2026 QAQ-Revival.
namespace Mira::Camera::Pad {
// Named by Xbox position.
enum Button : uint8_t {Off,L3,R3,Up,Down,Left,Right,A,B,X,Y,LB,LT,RB,RT,ButtonCount};
inline constexpr std::string_view names[ButtonCount]={
	"off","l3","r3","up","down","left","right","a","b","x","y","lb","lt","rb","rt"
};
enum class Stick : uint8_t {Off,Left,Right};
inline constexpr std::string_view sticks[]={"off","left","right"};
enum Action : uint8_t {Rise,Sink,RollLeft,RollRight,ZoomIn,ZoomOut,Fast,Reset,Count};
inline constexpr std::string_view fields[Count]={
	"pad_rise","pad_sink","pad_roll_left","pad_roll_right","pad_zoom_in","pad_zoom_out","pad_fast","pad_reset"
};
struct Bindings {
	std::array<Button,2> chord{L3,R3};
	Stick move=Stick::Left,turn=Stick::Right;
	std::array<Button,Count> buttons{RT,LT,LB,RB,Up,Down,L3,R3};
};

struct Sample {
	Vec2 left{},right{};
	std::array<float,ButtonCount> values{};
	Vec2 stick(Stick source) const {
		return source==Stick::Left?left:source==Stick::Right?right:Vec2{};
	}
};

struct Controls {
	Vec2 move{},turn{};
	float lift{},roll{},zoom{};
	bool fast{},reset{},toggle{};
};

// Consume both chord buttons until released, so releasing one stick first
// cannot reset the camera.
struct State {
	bool first=true;
	uint32_t suppressed{};
	Controls update(const Bindings &b,bool toggle,const Sample &raw) {
		Controls out;
		uint32_t held{};
		for (unsigned i=1;i<raw.values.size();++i) if (raw.values[i]>0.05f) held|=1u<<i;
		if (first) {suppressed=held;first=false;}
		suppressed&=held;
		const auto [a,c]=b.chord;
		if (toggle && raw.values[a]>=0.5f && raw.values[c]>=0.5f) {
			const auto mask=(1u<<a)|(1u<<c);
			out.toggle=!(suppressed&mask);
			suppressed|=mask;
		}
		auto value=[&](Action action) {
			const auto button=b.buttons[action];
			return suppressed&(1u<<button)?0.f:raw.values[button];
		};
		auto down=[&](Action action){return value(action)>=0.5f;};
		out.move=raw.stick(b.move);
		out.turn=raw.stick(b.turn);
		out.lift=value(Rise)-value(Sink);
		out.roll=float(down(RollLeft))-float(down(RollRight));
		out.zoom=float(down(ZoomIn))-float(down(ZoomOut));
		out.fast=down(Fast);
		out.reset=down(Reset);
		return out;
	}
};
}
