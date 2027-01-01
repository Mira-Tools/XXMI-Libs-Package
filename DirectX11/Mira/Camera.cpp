#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Xinput.h>
#include "Camera.h"
#include "CameraFrames.h"
#include "CameraRig.h"
#include "Keys.h"
#include "SettingsFiles.h"
#if __has_include("log.h")
#include "log.h"
#else
#include "../../log.h"
#endif
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <smmintrin.h>

namespace Mira::Camera {
std::atomic<bool> watching{false};
namespace {
constexpr const wchar_t *settingsFile=L"mira-camera.ini",*pathFile=L"mira-camera-path.txt";
constexpr size_t maxBytes=65536,minView=1024,maxCarried=4096;

double seconds() {
	static const double unit=[] {
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		return 1/double(f.QuadPart);
	}();
	LARGE_INTEGER t;
	QueryPerformanceCounter(&t);
	return double(t.QuadPart)*unit;
}
std::filesystem::path folder() {
	HMODULE module{};
	wchar_t name[32768];
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&folder),&module) || !GetModuleFileNameW(module,name,DWORD(std::size(name)))) return {};
	return std::filesystem::path(name).parent_path();
}
std::optional<std::string> read_file(const std::filesystem::path &path,size_t limit) {
	std::ifstream in(path,std::ios::binary);
	if (!in) return {};
	std::string bytes(limit+1,'\0');
	in.read(bytes.data(),std::streamsize(bytes.size()));
	if (in.bad()) return {};
	bytes.resize(size_t(in.gcount()));
	return bytes;
}
// The new contents are complete before they take the file's name.
bool replace_file(const std::filesystem::path &path,const std::string &bytes) {
	auto next=path;
	next+=L".new";
	{
		std::ofstream out(next,std::ios::binary|std::ios::trunc);
		if (!out.write(bytes.data(),std::streamsize(bytes.size())) || !out.flush()) return false;
	}
	return MoveFileExW(next.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
}
// Upload memory is not cached: read 16 bytes at a time, in order, it comes a line at a time.
void fetch(void *to,const void *from,size_t bytes) {
	if ((uintptr_t(from)|bytes)&15) {
		std::memcpy(to,from,bytes);
		return;
	}
	const auto *f=static_cast<const __m128i *>(from);
	auto *t=static_cast<__m128i *>(to);
	for (size_t i=0;i<bytes/16;++i) _mm_store_si128(t+i,_mm_stream_load_si128(const_cast<__m128i *>(f+i)));
}
uint64_t fingerprint(const Row *rows,size_t count) {
	uint64_t h=0x9e3779b97f4a7c15ull;
	for (size_t i=0;i<count;++i) {
		uint64_t w[2];
		std::memcpy(w,rows+i,16);
		h=(h^w[0])*0xff51afd7ed558ccdull;
		h=((h^(h>>32))+w[1])*0xc4ceb9fe1a85ec53ull;
		h^=h>>29;
	}
	return h;
}

struct Module final : Pilot {
	std::mutex lock;
	Settings settings;
	bool loaded{};
	Source *source{};
	Learner learner;
	Frames frames;
	Carrier carrier;
	Rig rig;
	// Presents, and those at which the main view, any camera, and the switch were last seen.
	uint64_t presents{},readAt{},switchedAt{};
	unsigned strange{},offers{};
	std::array<uint64_t,8> offered{};
	bool saidMissing{},saidOdd{},saidNothing{},saidBeyond{},beyond{};
	// Constants large enough for a View that held no projection.
	uint64_t passed{};
	size_t largest{};
	double spent{};
	// Controls gathered since the last frame of the main view.
	Buttons held,pending,last;
	// Switch bits that a tool asked for. Once one did, no key is needed.
	unsigned asked{};
	bool tool{};
	float mouseX{},mouseY{},wheel{};
	Pad::State pad;
	int padIndex=-1;
	uint64_t padAt{};
	bool outside{};
	double steered{};
	double lastPlace[3]{};
	bool placed{};
	float fov{};
	// What Wants reads without the lock.
	std::atomic<size_t> viewBytes{minView};
	std::atomic<bool> carrying{};
	std::atomic<Take> takes{};
	std::atomic<bool> flying{},posing{};
	std::atomic<Fade> fade{};
	std::atomic<unsigned> fadeCleared{},fadeLeft{};
	bool focused{};
	Status status;
	alignas(16) Row rows[maxRows];

	Module() {rig.settings=&settings;}

	bool armed() const {return settings.free_camera() || settings.lens() || source || (tool && settings.enabled);}
	bool wanted() const {
		const auto *f=frames.latest();
		return rig.on() || settings.lens() || source || (f && !f->plain());
	}
	void refresh() {
		const bool now=armed() && (!learner.layout() || wanted());
		if (!now) {
			frames.reset();
			carrier.clear();
			outside=placed=false;
		} else if (!Watching()) {
			readAt=presents;
			strange=0;
		}
		// Learning takes a look at every fourth frame only.
		viewBytes.store(learner.layout()?learner.layout()->rows*16:presents%4?maxBytes+1:minView,std::memory_order_relaxed);
		carrying.store(carrier.active(),std::memory_order_relaxed);
		flying.store(rig.on(),std::memory_order_relaxed);
		// Whoever is played has to move.
		if (!rig.driving()) posing.store(false,std::memory_order_relaxed);
		publish_fade();
		takes.store(rig.driving() && focused?settings.take:Take::Nothing,std::memory_order_relaxed);
		watching.store(now,std::memory_order_relaxed);
	}
	void pose(bool still) {
		if (posing.exchange(still)!=still) say(still?"Characters stand still":"Characters go on");
	}
	void publish_fade() {
		const auto when=settings.enabled?settings.noFade:NoFade::Off;
		fade.store(when==NoFade::Off?Fade::Game:when==NoFade::Always || rig.on() || outside?Fade::Cleared:Fade::Watched,std::memory_order_relaxed);
	}
	// The overlay writes to the log as well.
	void say(const char *text) {LogOverlay(LOG_INFO,"%s\n",text);}
	void stop(const char *why) {
		if (!rig.stop()) return;
		// The game has its keys back before the next frame.
		takes.store(Take::Nothing,std::memory_order_relaxed);
		off(why);
	}
	void off(const char *why) {
		LogInfo("Camera: off, %s; %llu Views and %llu other constants written, %llu Views left alone, %.1f us each\n",
			why,status.views,status.carried,status.unknown,cost());
		LogOverlay(LOG_INFO,"Free camera off\n");
	}
	float cost() const {return status.views?float(spent/double(status.views)*1e6):0;}

	void load() {
		loaded=true;
		auto &outcome=SettingsFiles::Begin("camera");
		const auto path=folder()/settingsFile;
		std::error_code ec;
		if (!std::filesystem::exists(path,ec)) {
			// Without the file nothing answers to a key. A source may still play.
			settings={};
			settings.enabled=false;
			stop("its settings are gone");
			return;
		}
		const auto text=read_file(path,16384);
		std::string error="it cannot be read";
		auto next=text?parse_settings(*text,error):std::nullopt;
		if (!next) {
			outcome.refuse("mira-camera.ini",error);
			LogInfo("Camera: mira-camera.ini, %s; the settings before stay\n",error.c_str());
			LogOverlay(LOG_WARNING,"mira-camera.ini: %s\n",error.c_str());
			return;
		}
		settings=*next;
		if (!settings.free_camera() && !(tool && settings.enabled)) stop("it has no switch");
		LogInfo("Camera: settings read, free camera %s, field of view %s, at most %g m away\n",
			settings.free_camera()?"on call":"without a switch",settings.lens()?"set":"the game's",settings.maxDistance);
	}

	Pad::Sample read_pad() {
		Pad::Sample s;
		if (!settings.pad) return s;
		XINPUT_STATE state{};
		// Asking for a gamepad that is not there takes long.
		if (padIndex>=0 && XInputGetState(DWORD(padIndex),&state)!=ERROR_SUCCESS) padIndex=-1;
		if (padIndex<0) {
			if (presents<padAt) return s;
			padAt=presents+240;
			for (int i=0;i<XUSER_MAX_COUNT && padIndex<0;++i) if (XInputGetState(DWORD(i),&state)==ERROR_SUCCESS) padIndex=i;
			if (padIndex<0) return s;
		}
		const auto &g=state.Gamepad;
		auto stick=[](SHORT x,SHORT y,int dead) {
			Vec2 v{float(x),float(y)};
			const float l=std::sqrt(v.x*v.x+v.y*v.y);
			if (l<=dead) return Vec2{};
			const float k=std::min((l-dead)/(32767-dead),1.f)/l;
			return Vec2{v.x*k,v.y*k};
		};
		s.left=stick(g.sThumbLX,g.sThumbLY,XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
		s.right=stick(g.sThumbRX,g.sThumbRY,XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
		constexpr struct {Pad::Button button;WORD bit;} bits[]={
			{Pad::L3,XINPUT_GAMEPAD_LEFT_THUMB},{Pad::R3,XINPUT_GAMEPAD_RIGHT_THUMB},{Pad::Up,XINPUT_GAMEPAD_DPAD_UP},
			{Pad::Down,XINPUT_GAMEPAD_DPAD_DOWN},{Pad::Left,XINPUT_GAMEPAD_DPAD_LEFT},{Pad::Right,XINPUT_GAMEPAD_DPAD_RIGHT},
			{Pad::A,XINPUT_GAMEPAD_A},{Pad::B,XINPUT_GAMEPAD_B},{Pad::X,XINPUT_GAMEPAD_X},{Pad::Y,XINPUT_GAMEPAD_Y},
			{Pad::LB,XINPUT_GAMEPAD_LEFT_SHOULDER},{Pad::RB,XINPUT_GAMEPAD_RIGHT_SHOULDER}};
		for (const auto &b:bits) s.values[b.button]=g.wButtons&b.bit?1.f:0.f;
		s.values[Pad::LT]=g.bLeftTrigger/255.f;
		s.values[Pad::RT]=g.bRightTrigger/255.f;
		return s;
	}
	Buttons poll() {
		Buttons b;
		DWORD owner{};
		const auto window=GetForegroundWindow();
		focused=window && GetWindowThreadProcessId(window,&owner) && owner==GetCurrentProcessId();
		if (!focused) {
			pad.first=true;
			b.away=true;
			return b;
		}
		auto down=[&](Key k) {return settings.keys[k] && KeyDown(settings.keys[k]);};
		auto axis=[&](Key plus,Key minus) {return float(down(plus))-float(down(minus));};
		const auto p=pad.update(settings.buttons,settings.padToggle,read_pad());
		if (down(Toggle)) b.switches|=ToggleKey;
		if (p.toggle) b.switches|=PadToggle;
		if (down(Hold)) b.switches|=HoldKey;
		if (!rig.on()) return b;
		auto &in=b.input;
		in.move={std::clamp(axis(Right,Left)+p.move.x,-1.f,1.f),std::clamp(axis(Forward,Back)+p.move.y,-1.f,1.f)};
		in.lift=axis(Up,Down)+p.lift;
		in.roll=axis(RollLeft,RollRight)+p.roll;
		in.stick={axis(TurnRight,TurnLeft)+p.turn.x,axis(TurnUp,TurnDown)+p.turn.y};
		in.zoom=std::clamp(axis(ZoomIn,ZoomOut)+p.zoom,-1.f,1.f);
		in.fast=down(Fast) || p.fast;
		in.slow=down(Slow);
		b.reset=down(Reset) || p.reset;
		b.pathAdd=down(PathAdd);
		b.pathPlay=down(PathPlay);
		b.pathClear=down(PathClear);
		b.pathSave=down(PathSave);
		b.pathLoad=down(PathLoad);
		b.shot=down(ShotKey);
		b.pose=down(FreezePose);
		b.around=down(Around);
		return b;
	}

	void frame(bool reload,double aspect) {
		if (reload || !loaded) load();
		// A lens or a free camera may not be asked for besides.
		publish_fade();
		++presents;
		frames.present(aspect);
		offers=0;
		if (!armed()) {
			refresh();
			return;
		}
		if (!learner.layout()) learn();
		else if (strange>120 && presents-readAt>120) {
			LogInfo("Camera: the View constants no longer fit, learning them again\n");
			learner.reset();
			strange=0;
			readAt=presents;
			stop("the View constants changed");
		}
		held=poll();
		constexpr bool Buttons::*once[]={&Buttons::reset,&Buttons::pathAdd,&Buttons::pathPlay,&Buttons::pathClear,
			&Buttons::pathSave,&Buttons::pathLoad,&Buttons::shot,&Buttons::around};
		for (const auto m:once) pending.*m|=held.*m && !(last.*m);
		if (held.pose && !last.pose && rig.driving()) pose(!posing);
		last=held;
		const auto events=rig.switched(held,std::exchange(asked,0u));
		if (events&TurnedOn) {
			switchedAt=presents;
			pending={};
			mouseX=mouseY=wheel=0;
			status.views=status.carried=status.unknown=0;
			spent=0;
			saidBeyond=false;
			if (!learner.layout()) {
				const auto p=learner.progress();
				rig.stop();
				LogInfo("Camera: not yet, the View constants are not understood; waiting for %s\n",p.missing.empty()?"a View":p.missing.c_str());
				LogOverlay(LOG_WARNING,"Free camera not ready: turn and move the game's camera a little first\n");
			} else say("Free camera on");
		}
		if (events&TurnedOff) {
			rig.stop();
			off("by its switch");
		}
		if (events&Held) say("Free camera rests, the game has the controls");
		if (events&Resumed) say("Free camera flies");
		if (rig.on() && presents-switchedAt>90 && frames.unseen()>60) stop("the main view is gone");
		refresh();
	}

	void learn() {
		learner.commit();
		const auto p=learner.progress();
		if (const auto *l=learner.layout()) {
			std::string text;
			for (const auto &s:l->slots) text+=std::string(text.empty()?"":" ")+name_of(s.field)+"@"+std::to_string(s.row);
			LogInfo("Camera: View constants understood after %u frames, %zu fields in %zu bytes: %s\n",
				p.frames,l->slots.size(),l->rows*16,text.c_str());
			if (!p.others.empty()) LogInfo("Camera: matrices that change with the camera and are not understood begin at rows %s\n",p.others.c_str());
			strange=0;
			readAt=presents;
		} else if (!saidMissing && p.frames>=600 && p.turned>=30 && p.moved>=30) {
			saidMissing=true;
			LogInfo("Camera: the View constants are not complete, the camera stays the game's; missing: %s\n",p.missing.c_str());
			LogOverlay(LOG_WARNING,"Free camera: this version of the game is not understood, see the log\n");
		} else if (!saidNothing && !p.frames && presents>=3600) {
			saidNothing=true;
			LogInfo("Camera: no View constants so far among %llu buffers from %zu to %zu bytes\n",passed,minView,largest);
		}
	}

	Answer act(Action action) {
		if (!loaded || !settings.enabled) return Answer::Disabled;
		tool=true;
		if (!learner.layout()) return action==Action::Off?Answer::Done:Answer::NotReady;
		switch (action) {
		case Action::On: asked=rig.on()?0:ToggleKey; return Answer::Done;
		case Action::Off: asked=rig.on()?ToggleKey:0; return Answer::Done;
		case Action::Hold: asked=rig.driving()?HoldKey:0; return rig.on()?Answer::Done:Answer::NotOn;
		case Action::Resume: asked=rig.held()?HoldKey:0; return rig.on()?Answer::Done:Answer::NotOn;
		default: break;
		}
		if (!rig.driving()) return Answer::NotOn;
		switch (action) {
		case Action::Reset: pending.reset=true; break;
		case Action::PathAdd: pending.pathAdd=true; break;
		case Action::PathPlay: pending.pathPlay=true; break;
		case Action::PathClear: pending.pathClear=true; break;
		case Action::PathSave: pending.pathSave=true; break;
		case Action::PathLoad: pending.pathLoad=true; break;
		case Action::Around: pending.around=true; break;
		case Action::PoseHold: pose(true); break;
		case Action::PoseRelease: pose(false); break;
		default: pending.shot=true;
		}
		return Answer::Done;
	}
	Answer lens(float fov,float offset) {
		if (!loaded || !settings.enabled) return Answer::Disabled;
		settings.fov=fov>0?std::clamp(fov,10.f,maxFov):0;
		settings.fovOffset=std::isfinite(offset)?std::clamp(offset,-90.f,90.f):0;
		return learner.layout()?Answer::Done:Answer::NotReady;
	}

	Eye steer(const View &view,bool cut) override {
		const double now=seconds();
		const float dt=float(std::clamp(now-steered,0.,.1));
		steered=now;
		const auto &e=view.now;
		if (rig.on()) {
			double way=0;
			for (int i=0;i<3;++i) way=std::max(way,std::abs(e.at[i]-lastPlace[i])/100);
			if (placed && way>std::max(15.f,2*settings.maxDistance)) stop(cut?"the game went elsewhere":"the game's camera jumped");
		}
		std::copy(std::begin(e.at),std::end(e.at),lastPlace);
		placed=true;
		const auto game=from_unreal(e);
		WorldPose given;
		Place feet;
		Rig::Scene scene{game,nullptr,nullptr,dt};
		if (source) {
			if (source->Sample(game,given)) scene.outside=&given;
			if (source->Subject(feet)) scene.subject=&feet;
		}
		outside=scene.outside!=nullptr;
		auto controls=held;
		controls.input.mouse={mouseX,mouseY};
		controls.input.wheel=wheel;
		mouseX=mouseY=wheel=0;
		const auto edges=std::exchange(pending,{});
		if (rig.driving()) {
			if (edges.pathSave) save();
			if (edges.pathLoad) load_keys();
		}
		const auto shown=rig.step(scene,controls,edges);
		notice();
		fov=shown.fov;
		if (source) source->Shown(shown);
		beyond=rig.on() && rig.turned>std::atan(1/e.lens.x)*180/pi;
		if (beyond && !std::exchange(saidBeyond,true)) say("Things the game's camera does not see are missing here");
		if (!rig.on() && !outside) {
			// The game's own camera, to the last bit, through another lens at most.
			Eye out=e;
			if (settings.lens()) out.lens=to_unreal(shown,e).lens;
			return out;
		}
		return to_unreal(shown,e);
	}
	void save() {
		const auto keys=rig.keys();
		const bool ok=!keys.empty() && replace_file(folder()/pathFile,format_path(keys));
		say(keys.empty()?"No keyframes to save":ok?"Camera path saved":"Camera path cannot be written");
	}
	void load_keys() {
		const auto text=read_file(folder()/pathFile,65536);
		auto keys=text?parse_path(*text):std::nullopt;
		say(!text?"No camera path to load":keys && rig.load(std::move(*keys))?"Camera path loaded":"Camera path is damaged");
	}
	void notice() {
		char text[64];
		switch (rig.notice) {
		case Rig::Notice::Added:
			std::snprintf(text,sizeof text,"Keyframe %zu",rig.keyframes());
			return say(text);
		case Rig::Notice::Full: return say("No room for more keyframes");
		case Rig::Notice::Cleared: return say("Keyframes cleared");
		case Rig::Notice::Playing: return say("Camera path plays");
		case Rig::Notice::Stopped: case Rig::Notice::Finished: return say("Camera path ends");
		case Rig::Notice::OutOfRange: return say("The subject is out of reach of the lens");
		case Rig::Notice::Empty: return say("Record keyframes first");
		case Rig::Notice::ShotOn: return say("Camera shot starts");
		case Rig::Notice::ShotOff: return say("Camera shot ends");
		default: return;
		}
	}

	Kind patch(void *constants,size_t bytes) {
		const auto *layout=learner.layout();
		const size_t count=std::min(bytes/16,maxRows);
		auto *to=static_cast<Row *>(constants);
		const bool room=layout && count>=layout->rows;
		if (!room && (layout?!carrier.active():bytes<minView)) return Kind::None;
		const double start=seconds();
		fetch(rows,constants,count*16);
		if (looks_like_view(rows,count)) {
			if (!layout) {
				offer(count);
				return Kind::Unknown;
			}
			View view;
			Field odd=Field::Count;
			if (!room || !read(*layout,rows,count,view,&odd)) {
				++status.unknown;
				if (room) ++strange;
				if (room && !saidOdd && strange>=60 && presents-readAt>60) {
					saidOdd=true;
					LogInfo("Camera: Views are passed over, first for %s\n",name_of(odd));
				}
				return Kind::Unknown;
			}
			strange=0;
			readAt=presents;
			if (frames.ours(view)) return Kind::Ours;
			const auto *before=frames.latest();
			const auto stamp=before?before->content:0;
			const auto *f=frames.place(view,fingerprint(rows,count),*this);
			if (!f) return Kind::Unknown;
			if (f->plain()) {
				if (carrier.active()) carrier.clear();
				carrying.store(false,std::memory_order_relaxed);
				return Kind::None;
			}
			if (f->content!=stamp || !carrier.active()) {
				carrier.set(f->game,f->shown);
				carrying.store(true,std::memory_order_relaxed);
			}
			write(*layout,rows,f->game,f->shown);
			for (const auto &s:layout->slots) std::memcpy(to+s.row,rows+s.row,s.height*16);
			++status.views;
			spent+=seconds()-start;
			return Kind::View;
		}
		if (!layout) {
			++passed;
			largest=std::max(largest,bytes);
		}
		if (!carrier.active() || bytes>maxCarried || !carrier.apply(rows,count)) return Kind::None;
		std::memcpy(constants,rows,count*16);
		++status.carried;
		return Kind::Carried;
	}
	void offer(size_t count) {
		if (presents%4 || offers>=4) return;
		const auto content=fingerprint(rows,count);
		if (std::find(offered.begin(),offered.end(),content)!=offered.end()) return;
		offered[(presents+offers)%offered.size()]=content;
		++offers;
		learner.offer(rows,count);
	}
};
Module &module() {
	// Lives as long as the process: render threads may outlast the statics.
	static auto &m=*new Module;
	return m;
}
std::atomic<bool> started{false};
}

bool Wants(size_t bytes) {
	if (!started.load(std::memory_order_acquire) || bytes<64 || bytes>maxBytes) return false;
	auto &m=module();
	return bytes>=m.viewBytes.load(std::memory_order_relaxed) ||
		(bytes<=maxCarried && m.carrying.load(std::memory_order_relaxed));
}

void Frame(bool reload,unsigned width,unsigned height) {
	// Without a file and a source, one look at the start and at every reload.
	static bool idle=false;
	if (idle && !reload && !started.load(std::memory_order_relaxed)) return;
	auto &m=module();
	std::lock_guard hold(m.lock);
	m.frame(reload,width && height?double(width)/height:0);
	started.store(m.armed(),std::memory_order_release);
	idle=true;
}

// A file that is read between two frames.
static void Reload() {
	auto &m=module();
	std::lock_guard hold(m.lock);
	m.load();
	m.publish_fade();
	// The next frame does not look when nothing is left to do.
	if (!m.armed()) m.refresh();
	started.store(m.armed(),std::memory_order_release);
}
static const bool settingsKnown=SettingsFiles::Add("camera",[] {return std::vector{folder()/settingsFile};},Reload);

Kind Patch(void *constants,size_t bytes) {
	if (!Watching() || !constants || bytes<64) return Kind::None;
	auto &m=module();
	std::lock_guard hold(m.lock);
	return m.patch(constants,bytes);
}

void SetSource(Source *source) {
	auto &m=module();
	std::lock_guard hold(m.lock);
	m.source=source;
	if (source) started.store(true,std::memory_order_release);
}
void AddMouse(float right,float down,float wheel) {
	if (Takes()==Take::Nothing) return;
	auto &m=module();
	std::lock_guard hold(m.lock);
	m.mouseX+=right;
	m.mouseY+=down;
	m.wheel+=wheel;
}
Answer Act(Action action) {
	auto &m=module();
	std::lock_guard hold(m.lock);
	const auto answer=m.act(action);
	started.store(m.armed(),std::memory_order_release);
	return answer;
}
Answer SetLens(float fov,float offset) {
	auto &m=module();
	std::lock_guard hold(m.lock);
	const auto answer=m.lens(fov,offset);
	started.store(m.armed(),std::memory_order_release);
	return answer;
}
Take Takes() {return started.load(std::memory_order_acquire)?module().takes.load(std::memory_order_relaxed):Take::Nothing;}
bool HoldsPose() {return started.load(std::memory_order_acquire) && module().posing.load(std::memory_order_relaxed);}
Fade FadeWanted() {return module().fade.load(std::memory_order_relaxed);}
void ReportFade(unsigned cleared,unsigned left) {
	module().fadeCleared.store(cleared,std::memory_order_relaxed);
	module().fadeLeft.store(left,std::memory_order_relaxed);
}
bool IsOn() {return started.load(std::memory_order_acquire) && module().flying.load(std::memory_order_relaxed);}
Status GetStatus() {
	auto &m=module();
	std::lock_guard hold(m.lock);
	auto s=m.status;
	s.enabled=m.loaded && m.settings.enabled;
	s.ready=m.learner.layout()!=nullptr;
	if (!s.ready) s.missing=m.learner.progress().missing;
	s.on=m.rig.on();
	s.held=m.rig.held();
	s.input=m.takes.load(std::memory_order_relaxed)!=Take::Nothing;
	s.playing=m.rig.playing();
	s.outside=m.outside;
	s.away=m.rig.away;
	s.turned=m.rig.turned;
	s.fov=m.fov;
	s.beyond=m.beyond;
	s.pose=m.posing.load(std::memory_order_relaxed);
	s.cost=m.cost();
	s.fade=m.fade.load(std::memory_order_relaxed);
	s.fadeCleared=m.fadeCleared.load(std::memory_order_relaxed);
	s.fadeLeft=m.fadeLeft.load(std::memory_order_relaxed);
	s.keyframes=unsigned(m.rig.keyframes());
	return s;
}
}
