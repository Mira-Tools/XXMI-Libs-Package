#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

// The controls of the free camera, without any engine. Taken from EFMR's
// src/game/camera_math.h (https://github.com/Mira-Tools/EFMR), MIT License,
// Copyright (c) 2026 QAQ-Revival, and extended here.
//
// Metres and degrees, left-handed, +X right, +Y up, +Z forward, quaternions
// x,y,z,w: the convention of EFMR's camera paths and motions. Unreal's world is
// also left-handed, in centimetres with X forward, Y right and Z up, so the two
// differ by a cyclic exchange of the axes; see FromUnreal and ToUnreal.
namespace Mira::Camera {
struct Vec2 {float x,y;};
struct Vec3 {float x,y,z;};
struct Quat {float x,y,z,w;};
// A place in the world. Worlds are kilometres wide, and a float no longer
// holds millimetres there.
struct Place {double x,y,z;};

inline constexpr float pi=3.14159265358979f;
inline constexpr float minFov=1,maxFov=150,maxPitch=89;

inline Vec3 operator+(Vec3 a,Vec3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec3 operator-(Vec3 a,Vec3 b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec3 operator*(Vec3 a,float s) {return {a.x*s,a.y*s,a.z*s};}
inline float dot(Vec3 a,Vec3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
inline float length(Vec3 a) {return std::sqrt(dot(a,a));}
inline Vec3 cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline Vec3 between(const Place &from,const Place &to) {
	return {float(to.x-from.x),float(to.y-from.y),float(to.z-from.z)};
}
inline Place operator+(const Place &a,Vec3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}

// a*b applies b first.
inline Quat operator*(Quat a,Quat b) {
	return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
	        a.w*b.y+a.y*b.w+a.z*b.x-a.x*b.z,
	        a.w*b.z+a.z*b.w+a.x*b.y-a.y*b.x,
	        a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline float dot(Quat a,Quat b) {return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;}
inline Quat conjugate(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
inline Quat normalize(Quat q) {
	const float n=std::sqrt(dot(q,q));
	return n>0?Quat{q.x/n,q.y/n,q.z/n,q.w/n}:Quat{0,0,0,1};
}
inline Vec3 rotate(Quat q,Vec3 v) {
	const Vec3 u{q.x,q.y,q.z};
	const auto t=cross(u,v)*2;
	return v+t*q.w+cross(u,t);
}
inline Quat axis_angle(Vec3 axis,float degrees) {
	const float h=degrees*pi/360;
	const float s=std::sin(h);
	return {axis.x*s,axis.y*s,axis.z*s,std::cos(h)};
}
// Roll about Z, then pitch about X, then yaw about Y. So yaw turns about the
// world vertical and pitch about the camera's own right axis. Positive pitch
// looks down, yaw turns right, roll tilts left.
inline Quat euler(float pitch,float yaw,float roll) {
	return axis_angle({0,1,0},yaw)*axis_angle({1,0,0},pitch)*axis_angle({0,0,1},roll);
}
struct Angles {float pitch,yaw,roll;};
// The inverse of euler for pitch within (-90, 90).
inline Angles angles(Quat q) {
	const auto f=rotate(q,{0,0,1}),r=rotate(q,{1,0,0}),u=rotate(q,{0,1,0});
	constexpr float deg=180/pi;
	return {std::asin(std::clamp(-f.y,-1.f,1.f))*deg,std::atan2(f.x,f.z)*deg,std::atan2(r.y,u.y)*deg};
}
inline float wrap(float a) {return a-360*std::floor((a+180)/360);}

inline float half_tan(float fov) {return std::tan(fov*pi/360);}
// Vertical field of view after magnifying by z.
inline float zoomed(float fov,float z) {
	return std::clamp(std::atan(half_tan(fov)/z)*360/pi,minFov,maxFov);
}
// The magnification range that keeps a base view within the limits, so
// zooming past a limit does not wind up an unseen factor.
inline float clamp_zoom(float fov,float z) {
	const float t=half_tan(std::clamp(fov,minFov,maxFov));
	return std::clamp(z,t/half_tan(maxFov),t/half_tan(minFov));
}

struct Pose {
	Vec3 position{};
	Quat rotation{0,0,0,1};
	float fov=60; // vertical, degrees
};
// A pose anywhere in the world.
struct WorldPose {
	Place position{};
	Quat rotation{0,0,0,1};
	float fov=60;
};

struct Speeds {
	// Metres per second, degrees per second, roll degrees per second,
	// magnification per wheel notch, mouse degrees per count.
	float move=3,turn=90,roll=45,wheel=1.1f,mouse=0.1f;
	// Moving the mouse up looks down.
	bool invert{};
};
// Wheel notches per second of a held zoom key or d-pad.
inline constexpr float heldZoomRate=10;
inline constexpr float fastFactor=4,slowFactor=0.25f;

// What of the keys, the mouse and the gamepad the game does without while the
// free camera flies. Keys leaves it the way of the mouse and the right stick,
// so that its own camera turns.
enum class Take : unsigned char {Nothing,Keys,Everything};

// One frame of input. Axes are -1..1 unless noted.
struct Input {
	Vec2 move{};       // x right, y forward: keys and left stick
	float lift{};      // world up
	float roll{};      // positive tilts left
	Vec2 mouse{};      // counts moved: +x right, +y towards the user
	Vec2 turn{};       // degrees the game's camera turned: +x right, +y down
	Vec2 stick{};      // turn keys and right stick: +y up
	float wheel{};     // notches, positive zooms in
	float zoom{};      // held zoom, positive zooms in
	bool fast{},slow{};
};

// The free camera's absolute pose.
struct Free {
	Vec3 position{};
	float pitch{},yaw{},roll{},fov=60,zoom=1;
	void start(const Pose &p) {
		turn_to(p.rotation);
		position=p.position;
		fov=p.fov;
		zoom=1;
	}
	void turn_to(Quat q) {
		const auto a=angles(q);
		pitch=std::clamp(a.pitch,-maxPitch,maxPitch);
		yaw=a.yaw;
		roll=a.roll;
	}
	// Back to the game camera, level and at its field of view.
	void reset(const Pose &p) {start(p);roll=0;}
	Pose pose() const {return {position,normalize(euler(pitch,yaw,roll)),zoomed(fov,zoom)};}
	// dt is capped at 0.1 s. The mouse turns per count, not per second:
	// right turns right, up looks up.
	void step(const Input &in,float dt,const Speeds &s) {
		const float t=std::clamp(dt,0.f,0.1f),sign=s.invert?-1.f:1.f;
		yaw=wrap(yaw+in.turn.x+in.mouse.x*s.mouse+in.stick.x*s.turn*t);
		pitch=std::clamp(pitch+sign*(in.turn.y+in.mouse.y*s.mouse)-in.stick.y*s.turn*t,-maxPitch,maxPitch);
		roll=wrap(roll+std::clamp(in.roll,-1.f,1.f)*s.roll*t);
		Vec2 m=in.move;
		if (const float l=std::sqrt(m.x*m.x+m.y*m.y);l>1) m={m.x/l,m.y/l};
		const float speed=s.move*(in.fast?fastFactor:1)*(in.slow?slowFactor:1)*t;
		position=position+rotate(euler(pitch,yaw,roll),Vec3{m.x,0,m.y}*speed)+
			Vec3{0,std::clamp(in.lift,-1.f,1.f)*speed,0};
		zoom=clamp_zoom(fov,zoom*std::pow(s.wheel,in.wheel+in.zoom*heldZoomRate*t));
	}
};

// The picture trails the controls: how far it still is behind the free
// view. Only what the controls change is added, so a followed character, a
// path or a shot moves the picture without delay.
struct Smooth {
	Vec3 position{};
	// Degrees, and the logarithm of the magnification.
	float pitch{},yaw{},roll{},zoom{};
	void push(const Free &before,const Free &after) {
		position=position+(after.position-before.position);
		pitch+=after.pitch-before.pitch;
		yaw+=wrap(after.yaw-before.yaw);
		roll+=wrap(after.roll-before.roll);
		zoom+=std::log(after.zoom/before.zoom);
	}
	// amount in 0..1: 0 catches up at once, 1 at the slowest rate.
	void settle(float dt,float amount) {
		const float keep=amount>0?std::exp(-std::lerp(fastest,slowest,amount)*std::clamp(dt,0.f,0.1f)):0;
		position=position*keep;
		pitch*=keep;
		yaw*=keep;
		roll*=keep;
		zoom*=keep;
	}
	Free shown(const Free &view) const {
		Free f=view;
		f.position=view.position-position;
		f.pitch=view.pitch-pitch;
		f.yaw=wrap(view.yaw-yaw);
		f.roll=wrap(view.roll-roll);
		f.zoom=view.zoom*std::exp(-zoom);
		return f;
	}
	// Shares of the distance per second, as rates of an exponential.
	static constexpr float fastest=30,slowest=1.5f;
};

// What a hand that holds the camera does to it. Each part is a few slow waves
// that do not meet again for minutes.
struct Sway {
	double time{};
	// amount in 0..1. The picture moves as much through a long lens as through a short one.
	WorldPose apply(WorldPose p,float dt,float amount) {
		if (!(amount>0)) return p;
		time+=std::clamp(dt,0.f,0.1f);
		const auto wave=[&](double a,double b,double c,double phase) {
			const double t=2*3.14159265358979323846*time;
			return float((std::sin(t*a+phase)+.6*std::sin(t*b+2*phase)+.3*std::sin(t*c+3*phase))/1.9);
		};
		const float angle=amount*std::min(half_tan(p.fov)/half_tan(60),1.f);
		const auto by=euler(.7f*angle*wave(.31,.83,1.9,.4),.7f*angle*wave(.27,.71,1.7,1.9),.35f*angle*wave(.19,.53,1.3,3.1));
		const auto shift=rotate(p.rotation,Vec3{wave(.23,.61,1.1,.9),wave(.29,.77,2.1,2.3),.5f*wave(.17,.43,.9,4.2)})*(.015f*amount);
		p.position=p.position+shift;
		p.rotation=normalize(p.rotation*by);
		return p;
	}
};

enum Switch : unsigned {ToggleKey=1,PadToggle=2,HoldKey=4};
enum Event : unsigned {NoEvent=0,TurnedOn=1,TurnedOff=2,Held=4,Resumed=8};

// On, off and hold. Held keeps the camera in place and hands the controls
// back to the character.
struct Mode {
	bool on{},held{};
	unsigned previous{};
	bool driving() const {return on && !held;}
	unsigned stop() {
		if (!on) return NoEvent;
		on=held=false;
		return TurnedOff;
	}
	// pressed: Switch bits held now.
	unsigned step(unsigned pressed) {
		const unsigned edges=pressed&~previous;
		previous=pressed;
		return press(edges);
	}
	// edges: switches that go down now.
	unsigned press(unsigned edges) {
		if (edges&(ToggleKey|PadToggle)) {
			if (on) return stop();
			on=true;
			held=false;
			return TurnedOn;
		}
		if (on && (edges&HoldKey)) {
			held=!held;
			return held?Held:Resumed;
		}
		return NoEvent;
	}
};

inline float distance(Vec3 a,Vec3 b) {return length(a-b);}

// Shortest rotation from a to b at t in 0..1.
inline Quat slerp(Quat a,Quat b,float t) {
	float d=dot(a,b);
	if (d<0) {
		b={-b.x,-b.y,-b.z,-b.w};
		d=-d;
	}
	float wa=1-t,wb=t;
	// Nearly equal rotations blend linearly and normalise.
	if (d<0.9995f) {
		const float angle=std::acos(d),s=std::sin(angle);
		wa=std::sin(wa*angle)/s;
		wb=std::sin(wb*angle)/s;
	}
	return normalize({a.x*wa+b.x*wb,a.y*wa+b.y*wb,a.z*wa+b.z*wb,a.w*wa+b.w*wb});
}
// Uniform Catmull-Rom between p1 and p2 at t in 0..1.
inline Vec3 catmull_rom(Vec3 p0,Vec3 p1,Vec3 p2,Vec3 p3,float t) {
	const float t2=t*t,t3=t2*t;
	return (p1*2+(p2-p0)*t+(p0*2-p1*5+p2*4-p3)*t2+(p1*3-p0-p2*3+p3)*t3)*0.5f;
}

// How far the view may leave the game's, in metres or degrees. The last
// quarter of the way slows every step outwards, so the view comes to rest at
// the limit and turns back without delay.
inline float tethered(float before,float now,float limit) {
	if (!(limit>0) || now<=before) return now;
	const float slow=0.75f*limit;
	if (now<=slow) return now;
	const float from=std::max(before,slow);
	if (from>=limit) return std::max(limit,before);
	// The same as many small steps, whatever the frame rate.
	return std::min(limit-(limit-from)*std::exp(-(now-from)/(limit-slow)),limit);
}
// The same bend for a position that is given rather than steered.
inline float softened(float now,float limit) {return tethered(0,now,limit);}

inline constexpr size_t maxKeyframes=64;
// Seconds from one keyframe to the next.
inline constexpr float minSegment=0.2f,maxSegment=60;
// Metres to the subject of a dolly zoom or a shot.
inline constexpr float minSubject=0.1f,maxSubject=1000;

// The half-height of the frame at the subject is depth * tan(vertical FOV/2).
// Store the subject relative to the first key to avoid subtracting two
// large world coordinates after adding a small distance.
struct DollyZoom {
	Free before;
	Vec3 forward;
	float depth,halfHeight,endDepth;

	bool frame(Pose &pose,const Pose &first,bool automatic,float progress) const {
		float z{};
		if (automatic) {
			z=std::lerp(depth,endDepth,progress);
			pose.position=first.position+forward*(depth-z);
		} else {
			const auto toSubject=(first.position-pose.position)+forward*depth;
			z=dot(toSubject,rotate(pose.rotation,{0,0,1}));
		}
		// A point behind the camera cannot be framed. Also stop before
		// the requested composition would exceed the lens limits.
		constexpr float tolerance=1e-5f;
		if (!std::isfinite(z) || z<minSubject*(1-tolerance) || z>maxSubject*(1+tolerance)) return false;
		const float fov=std::atan2(halfHeight,z)*360/pi;
		if (!std::isfinite(fov) || fov<minFov*(1-tolerance) || fov>maxFov*(1+tolerance)) return false;
		pose.fov=std::clamp(fov,minFov,maxFov);
		return true;
	}
};

// Keyframes of the free camera and their playback.
struct Path {
	std::vector<Pose> keys;
	bool playing{};
	std::optional<DollyZoom> dolly;
	// Seconds into the current pass.
	double time{};
	// Recording stops the playback. False once full.
	bool add(const Pose &p) {
		playing=false;
		dolly.reset();
		if (keys.size()>=maxKeyframes) return false;
		keys.push_back(p);
		return true;
	}
	void clear() {
		keys.clear();
		playing=false;
		dolly.reset();
	}
	// Plays from the first keyframe; needs two.
	bool play() {
		if (keys.size()<2) return false;
		dolly.reset();
		playing=true;
		time=0;
		return true;
	}
	bool play_dolly(const Free &view,float depth,float targetFov) {
		if (keys.empty() || !(depth>=minSubject && depth<=maxSubject) ||
			!(targetFov>=minFov && targetFov<=maxFov)) return false;
		const auto &first=keys.front();
		if (!(first.fov>=minFov && first.fov<=maxFov)) return false;
		const float h=depth*half_tan(first.fov);
		dolly=DollyZoom{view,rotate(first.rotation,{0,0,1}),depth,h,
		                std::clamp(h/half_tan(targetFov),minSubject,maxSubject)};
		playing=true;
		time=0;
		return true;
	}
	void stop(Free &view) {
		if (dolly) view=dolly->before;
		dolly.reset();
		playing=false;
	}
	double span(float segment) const {
		if (dolly && keys.size()==1) return segment;
		return keys.size()<2?0:double(segment)*double(keys.size()-1);
	}
	float progress(double t,float segment,bool ease) const {
		const float u=float(std::clamp(t/span(segment),0.,1.));
		return ease?u*u*(3-2*u):u;
	}
	// The pose at t seconds into a pass. Ease slows the start and end of the
	// whole pass, not of each segment.
	Pose at(double t,float segment,bool ease) const {
		if (keys.size()<2) return keys.empty()?Pose{}:keys.front();
		const float u=progress(t,segment,ease);
		const size_t last=keys.size()-1;
		const float x=u*float(last);
		const size_t i=std::min(size_t(x),last-1);
		const float f=x-float(i);
		const auto &a=keys[i?i-1:0],&b=keys[i],&c=keys[i+1],&d=keys[std::min(i+2,last)];
		return {catmull_rom(a.position,b.position,c.position,d.position,f),slerp(b.rotation,c.rotation,f),
		        b.fov+(c.fov-b.fov)*f};
	}
	enum : unsigned {Looped=1,Finished=2,OutOfRange=3};
	// Advances real time, at most 0.1 s a frame. At the end a loop starts
	// again from the first keyframe; otherwise playback stops on the last.
	unsigned advance(float dt,float segment,bool loop) {
		if (!playing) return 0;
		time+=std::clamp(dt,0.f,0.1f);
		const double total=span(segment);
		if (time<total) return 0;
		if (loop) {
			time=std::fmod(time,total);
			return Looped;
		}
		time=total;
		playing=false;
		return Finished;
	}
	unsigned step(Free &view,float dt,float segment,bool loop,bool ease) {
		if (!playing) return 0;
		const auto event=advance(dt,segment,loop);
		auto pose=at(time,segment,ease);
		if (dolly) {
			const bool automatic=keys.size()==1;
			if (!dolly->frame(pose,keys.front(),automatic,automatic?progress(time,segment,ease):0)) {
				stop(view);
				return OutOfRange;
			}
			// Natural completion keeps the end composition. A later stop
			// must never restore an old camera or alter the recorded keys.
			if (!playing) dolly.reset();
		}
		view.start(pose);
		return event;
	}
};

// Camera moves around a subject: around it, up or down past it, or sideways
// along the view.
enum class ShotKind {Off,Orbit,Crane,Truck};
inline constexpr float maxShotSpeed=360,maxShotSeconds=600,maxShotHeight=10;
struct Shot {
	ShotKind kind{};
	bool playing{};
	// Degrees or metres per second; negative goes the other way.
	float speed{};
	// Seconds into the move, and its length, 0 until stopped.
	double time{},end{};
	Vec3 target{};
	// The view turns to the target from here.
	float pitch{},yaw{};
	// Seconds a move takes to gather speed and to lose it.
	static constexpr double ramp=0.6;
	bool start(ShotKind which,float rate,float seconds,const Free &view,Vec3 at) {
		if (which==ShotKind::Off) return false;
		*this={which,true,rate,0,seconds,at,view.pitch,view.yaw};
		return true;
	}
	// Slows down to a stop. While already slowing down, stops at once.
	void finish() {
		const double stop=time+std::min(time,ramp);
		if (!(stop>0) || (end>0 && stop>=end)) playing=false;
		else end=stop;
	}
	// carry: the move also goes along with the subject, as an orbit always does.
	void step(Free &view,float dt,Vec3 at,bool carry) {
		if (!playing) return;
		const double before=covered(time);
		time+=std::clamp(dt,0.f,0.1f);
		if (end>0 && time>=end) {
			time=end;
			playing=false;
		}
		const float way=float(covered(time)-before)*speed;
		if (carry || kind==ShotKind::Orbit) view.position=view.position+(at-target);
		target=at;
		if (kind==ShotKind::Truck) {
			view.position=view.position+rotate(view.pose().rotation,{1,0,0})*way;
			return;
		}
		if (kind==ShotKind::Orbit) view.position=target+rotate(axis_angle({0,1,0},way),view.position-target);
		else view.position.y+=way;
		const auto to=target-view.position;
		const float flat=std::sqrt(to.x*to.x+to.z*to.z);
		constexpr float deg=180/pi,close=1e-3f;
		if (flat<close && std::abs(to.y)<close) return;
		const float u=float(std::min(time/ramp,1.)),turn=u*u*(3-2*u);
		view.pitch=std::lerp(pitch,std::clamp(std::atan2(-to.y,flat)*deg,-maxPitch,maxPitch),turn);
		// Straight above or below, any heading looks at the target.
		if (flat>=close) view.yaw=wrap(yaw+wrap(std::atan2(to.x,to.z)*deg-yaw)*turn);
	}
private:
	// Seconds at full speed that cover the same way.
	static double eased(double t) {
		const double u=t/ramp;
		return u<1?ramp*u*u*u*(1-u/2):t-ramp/2;
	}
	double covered(double t) const {return end>0 && t>end/2?2*eased(end/2)-eased(end-t):eased(t);}
};
}
