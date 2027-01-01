#include "CameraRig.h"
#include <algorithm>
#include <cmath>

namespace Mira::Camera {
namespace {
constexpr double metre=100;
constexpr int axisOf[3]={1,2,0}; // our x, y, z in Unreal's
float full_turn(Quat a,Quat b) {return 2*std::acos(std::min(std::abs(dot(a,b)),1.f))*180/pi;}
}

WorldPose from_unreal(const Eye &eye) {
	// The columns of the rotation are the camera's right, up and forward.
	double r[3][3];
	for (int i=0;i<3;++i) for (int j=0;j<3;++j) r[i][j]=eye.axis[axisOf[i]][j];
	double q[4];
	const double trace=r[0][0]+r[1][1]+r[2][2];
	if (trace>0) {
		const double s=std::sqrt(trace+1)*2;
		q[3]=s/4;
		q[0]=(r[2][1]-r[1][2])/s;
		q[1]=(r[0][2]-r[2][0])/s;
		q[2]=(r[1][0]-r[0][1])/s;
	} else {
		const int i=r[0][0]>r[1][1]?(r[0][0]>r[2][2]?0:2):(r[1][1]>r[2][2]?1:2),j=(i+1)%3,k=(i+2)%3;
		const double s=std::sqrt(1+r[i][i]-r[j][j]-r[k][k])*2;
		q[i]=s/4;
		q[j]=(r[j][i]+r[i][j])/s;
		q[k]=(r[k][i]+r[i][k])/s;
		q[3]=(r[k][j]-r[j][k])/s;
	}
	return {{eye.at[1]/metre,eye.at[2]/metre,eye.at[0]/metre},
	        normalize({float(q[0]),float(q[1]),float(q[2]),float(q[3])}),
	        float(std::atan(1/eye.lens.y)*360/3.14159265358979323846)};
}

Eye to_unreal(const WorldPose &pose,const Eye &game) {
	Eye e=game;
	double x=pose.rotation.x,y=pose.rotation.y,z=pose.rotation.z,w=pose.rotation.w;
	const double n=std::sqrt(x*x+y*y+z*z+w*w);
	x/=n;y/=n;z/=n;w/=n;
	const double r[3][3]{{1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)},
	                     {2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)},
	                     {2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)}};
	const double at[3]{pose.position.x,pose.position.y,pose.position.z};
	for (int i=0;i<3;++i) {
		for (int j=0;j<3;++j) e.axis[axisOf[i]][j]=r[i][j];
		// Shaders get this number in single precision, so the matrices have to
		// be built around the same one.
		e.at[axisOf[i]]=float(at[i]*metre);
	}
	const double now=1/std::tan(double(std::clamp(pose.fov,minFov,maxFov))*3.14159265358979323846/360);
	// The game's own angle comes back rounded to a float.
	if (std::abs(now-game.lens.y)>1e-6*now) {
		e.lens.x=game.lens.x*now/game.lens.y;
		e.lens.y=now;
	}
	return e;
}

unsigned Rig::switched(const Buttons &b,unsigned asked) {
	// Nobody presses anything then, and what is held on returning has to be let
	// go of first.
	if (b.away) mode.previous=~0u;
	auto events=mode.step(b.away?~0u:b.switches);
	// One answer a frame: a key that says the same must not undo it.
	if (!events && asked) events=mode.press(asked);
	if (events&TurnedOn) starting=true;
	return events;
}
unsigned Rig::stop() {
	path.stop(free);
	shot.playing=false;
	return mode.stop();
}

std::vector<WorldPose> Rig::keys() const {
	std::vector<WorldPose> out;
	for (const auto &k:path.keys) out.push_back(world(k));
	return out;
}
bool Rig::load(std::vector<WorldPose> keys) {
	if (keys.empty() || keys.size()>maxKeyframes) return false;
	path.clear();
	shot.playing=false;
	if (settings->pathHere) {
		// The first keyframe goes to the present view, turned about the vertical only.
		const auto first=keys.front();
		const auto by=axis_angle({0,1,0},wrap(free.yaw-angles(first.rotation).yaw));
		for (auto &k:keys) {
			k.position=origin+(free.position+rotate(by,between(first.position,k.position)));
			k.rotation=normalize(by*k.rotation);
		}
	}
	for (const auto &k:keys) path.add(local(k));
	return true;
}

void Rig::begin(const WorldPose &from) {
	// Keyframes stay where they are in the world.
	const auto moved=between(from.position,origin);
	for (auto &k:path.keys) k.position=k.position+moved;
	origin=from.position;
	free.start(local(from));
	smooth={};
	shot.playing=false;
	lastSubject.reset();
	starting=false;
}

void Rig::play_path() {
	const auto &s=*settings;
	if (path.playing) {
		path.stop(free);
		notice=Notice::Stopped;
	} else if (s.dollyZoom?path.play_dolly(free,s.pathSubjectDistance,s.pathTargetFov):path.play()) {
		smooth={};
		shot.playing=false;
		notice=Notice::Playing;
	} else notice=Notice::Empty;
}

WorldPose Rig::step(const Scene &scene,const Buttons &b,const Buttons &edges) {
	const auto &s=*settings;
	notice=Notice::None;
	auto base=scene.game;
	if (s.fov) base.fov=s.fov;
	base.fov=std::clamp(base.fov+s.fovOffset,minFov,maxFov);
	auto limited=[&](WorldPose p) {
		// A camera that is given: the same place always bends the same way.
		const auto off=between(base.position,p.position);
		const float reach=length(off);
		if (s.maxDistance>0 && reach>0) p.position=base.position+off*(softened(reach,s.maxDistance)/reach);
		const float wide=full_turn(base.rotation,p.rotation);
		if (s.maxTurn>0 && wide>0) p.rotation=slerp(base.rotation,p.rotation,softened(wide,s.maxTurn)/wide);
		return p;
	};
	auto report=[&](const WorldPose &p) {
		away=length(between(scene.game.position,p.position));
		turned=full_turn(scene.game.rotation,p.rotation);
		return p;
	};
	const auto outside=scene.outside?std::optional(limited(*scene.outside)):std::nullopt;
	if (!mode.on) {
		if (outside) return report(*outside);
		away=turned=0;
		return base;
	}
	if (starting) {
		const auto from=outside?*outside:base;
		begin(from);
		lastGame=between(origin,base.position);
		lastTurn=angles(base.rotation);
		lastAway=length(lastGame);
		lastTurned=full_turn(base.rotation,from.rotation);
	}
	const auto game=local(base);
	const auto turn=angles(base.rotation);
	const float dt=std::clamp(scene.dt,0.f,0.1f);
	std::optional<Vec3> subject;
	if (scene.subject) subject=between(origin,*scene.subject);

	if (s.follow && !path.playing && !shot.playing) {
		// Without the character's place, the game's camera goes where it goes.
		if (subject && lastSubject) free.position=free.position+(*subject-*lastSubject);
		else if (!subject) free.position=free.position+(game.position-lastGame);
	}
	lastSubject=subject;

	if (mode.driving()) {
		if (edges.reset) {
			path.stop(free);
			shot.playing=false;
			free.reset(game);
			smooth={};
			lastAway=lastTurned=0;
		}
		if (edges.pathAdd) {
			path.stop(free);
			auto pose=smooth.shown(free).pose();
			notice=path.add(pose)?Notice::Added:Notice::Full;
		}
		if (edges.pathClear) {
			path.stop(free);
			path.clear();
			notice=Notice::Cleared;
		}
		if (edges.pathPlay) play_path();
		if (edges.shot) {
			if (shot.playing) shot.finish();
			else {
				path.stop(free);
				free=smooth.shown(free);
				smooth={};
				shot.start(s.shot,s.shot_speed(),s.shotSeconds,free,{});
				shot.target=subject?*subject+Vec3{0,s.shotHeight,0}:game.position+rotate(game.rotation,{0,0,s.subjectDistance});
			}
			notice=shot.playing?Notice::ShotOn:Notice::ShotOff;
		}
	}

	if (mode.driving() && edges.around && !(shot.playing && shot.end>0)) {
		// A quarter of the way around the subject, with the time it takes to gather speed and to lose it.
		path.stop(free);
		free=smooth.shown(free);
		smooth={};
		shot.start(ShotKind::Orbit,90,float(1+Shot::ramp),free,{});
		shot.target=subject?*subject+Vec3{0,s.shotHeight,0}:game.position+rotate(game.rotation,{0,0,s.subjectDistance});
	}

	if (path.playing) {
		const auto event=path.step(free,dt,s.pathSegment,s.pathLoop,s.pathEase);
		if (event==Path::OutOfRange) notice=Notice::OutOfRange;
		else if (event==Path::Finished) notice=Notice::Finished;
		smooth={};
	} else if (shot.playing) {
		// Third-person cameras look at the character from a few metres.
		const auto at=subject?*subject+Vec3{0,s.shotHeight,0}:game.position+rotate(game.rotation,{0,0,s.subjectDistance});
		shot.step(free,dt,at,s.follow);
		if (!shot.playing && s.shot!=ShotKind::Off) notice=Notice::ShotOff;
	} else if (mode.driving()) {
		const auto before=free;
		auto in=b.input;
		if (s.turnWithGame) in.turn={wrap(turn.yaw-lastTurn.yaw),turn.pitch-lastTurn.pitch};
		free.step(in,dt,s.speeds);
		smooth.push(before,free);
	}
	smooth.settle(dt,s.smoothing);
	const bool given=playing();
	auto view=smooth.shown(free);

	WorldPose out;
	if (given) {
		out=limited(world(view.pose()));
		lastAway=length(between(base.position,out.position));
		lastTurned=full_turn(base.rotation,out.rotation);
	} else {
		// Steered: only what leads outwards is slowed, whether the view leaves
		// or the character walks away from it.
		auto pose=view.pose();
		const auto off=pose.position-game.position;
		if (const float reach=length(off);s.maxDistance>0 && reach>0) {
			float allowed=tethered(std::min(lastAway,reach),reach,s.maxDistance);
			if (lastAway>s.maxDistance) allowed=s.maxDistance+(std::min(allowed,lastAway)-s.maxDistance)*std::exp(-8*dt);
			if (allowed<reach) {
				const auto pull=off*(allowed/reach)-off;
				pose.position=pose.position+pull;
				free.position=free.position+pull;
			}
			lastAway=length(pose.position-game.position);
		}
		if (const float wide=full_turn(game.rotation,pose.rotation);s.maxTurn>0 && wide>0) {
			float allowed=tethered(std::min(lastTurned,wide),wide,s.maxTurn);
			if (lastTurned>s.maxTurn) allowed=s.maxTurn+(std::min(allowed,lastTurned)-s.maxTurn)*std::exp(-8*dt);
			if (allowed<wide) {
				pose.rotation=slerp(game.rotation,pose.rotation,allowed/wide);
				free.turn_to(pose.rotation);
				smooth.pitch=smooth.yaw=smooth.roll=0;
			}
			lastTurned=full_turn(game.rotation,pose.rotation);
		}
		out=world(pose);
	}
	lastGame=game.position;
	lastTurn=turn;
	return sway.apply(report(out),dt,s.shake);
}
}
