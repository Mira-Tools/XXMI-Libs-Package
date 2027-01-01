// The free camera without a game: settings, controls, limits, paths, shots,
// other modules' cameras and the change of axes.
//   cl /std:c++20 /EHsc /O2 /MT camera_rig.cpp
#include "../../DirectX11/Mira/CameraSettings.cpp"
#include "../../DirectX11/Mira/CameraRig.cpp"
#include <cstdio>
#include <random>

using namespace Mira::Camera;

static int failures;
#define CHECK(x) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: %s\n",__FILE__,__LINE__,#x);}} while (0)

static bool approx(double a,double b,double by=1e-4) {return std::abs(a-b)<=by;}
static bool approx(Vec3 a,Vec3 b,float by=1e-3f) {return length(a-b)<=by;}
static float apart(const WorldPose &a,const WorldPose &b) {return length(between(a.position,b.position));}
static Settings settings(std::string text) {
	std::string error;
	const auto s=parse_settings("[camera]\n"+text,error);
	if (!s) {
		++failures;
		std::printf("FAILED settings \"%s\": %s\n",text.c_str(),error.c_str());
		return {};
	}
	return *s;
}
static Eye eye_at(double x,double y,double z,double yaw,double pitch,double roll,double fov=50) {
	// Unreal: yaw turns right about Z, pitch looks up.
	WorldPose p{{y/100,z/100,x/100},normalize(euler(float(-pitch),float(yaw),float(-roll))),float(fov)};
	Eye e;
	e.lens={1,16./9,.0001,-.0002,0,10};
	return to_unreal(p,e);
}

static void axes() {
	// Looking along Unreal's X from 1, 2, 3 metres.
	const auto e=eye_at(100,200,300,0,0,0,60);
	CHECK(approx(e.at[0],100,1e-3) && approx(e.at[1],200,1e-3) && approx(e.at[2],300,1e-3));
	CHECK(approx(e.axis[0][2],1) && approx(e.axis[1][0],1) && approx(e.axis[2][1],1));
	// A turn to the right looks along Y, a look up along Z.
	const auto right=eye_at(0,0,0,90,0,0),up=eye_at(0,0,0,0,80,0);
	CHECK(approx(right.axis[1][2],1) && approx(right.axis[0][0],-1));
	CHECK(up.axis[2][2]>.98);
	CHECK(approx(e.lens.y,1/std::tan(pi/6),1e-6) && approx(e.lens.x/e.lens.y,9./16,1e-9) && e.lens.b==10);
	std::mt19937 rng(4);
	std::uniform_real_distribution<double> any(-1,1);
	double worst=0,place=0,lens=0;
	for (int i=0;i<20000;++i) {
		const auto a=eye_at(any(rng)*1e6,any(rng)*1e6,any(rng)*1e5,any(rng)*180,any(rng)*89,any(rng)*180,any(rng)*70+75);
		const auto b=to_unreal(from_unreal(a),a);
		for (int k=0;k<9;++k) worst=std::max(worst,std::abs(a.axis[k/3][k%3]-b.axis[k/3][k%3]));
		for (int k=0;k<3;++k) place=std::max(place,std::abs(a.at[k]-b.at[k]));
		lens=std::max(lens,std::abs(a.lens.y-b.lens.y));
	}
	std::printf("axes: a camera there and back again: direction %.1e, place %.1e cm, lens %.1e\n",worst,place,lens);
	CHECK(worst<1e-6 && place==0 && lens==0);
}

struct Stage {
	Settings s;
	Rig rig;
	Eye game=eye_at(12345,-6789,500,30,-10,0);
	WorldPose last{};
	Buttons previous;
	bool subjectKnown{};
	Place subject{};
	std::optional<WorldPose> outside;
	explicit Stage(std::string text) : s(settings(text)) {rig.settings=&s;}
	WorldPose step(Buttons b={},float dt=1/60.f) {
		rig.switched(b);
		auto edges=b;
		edges.reset&=!previous.reset;
		edges.pathAdd&=!previous.pathAdd;
		edges.pathPlay&=!previous.pathPlay;
		edges.pathClear&=!previous.pathClear;
		edges.shot&=!previous.shot;
		edges.around&=!previous.around;
		previous=b;
		Rig::Scene scene{from_unreal(game),outside?&*outside:nullptr,subjectKnown?&subject:nullptr,dt};
		return last=rig.step(scene,b,edges);
	}
	void on() {
		Buttons b;
		b.switches=ToggleKey;
		step(b);
		step();
	}
	void walk(double x,double y,double z) {
		game.at[0]+=x;
		game.at[1]+=y;
		game.at[2]+=z;
	}
	WorldPose base() const {return from_unreal(game);}
};
static Buttons ahead(float x=0,float y=1) {
	Buttons b;
	b.input.move={x,y};
	return b;
}

static void parsing() {
	const auto d=settings("");
	CHECK(!d.free_camera() && !d.lens() && d.maxDistance==8 && !d.maxTurn && d.keys[Forward]==VK_NUMPAD8 && !d.keys[PathAdd] && !d.keys[ShotKey]);
	const auto s=settings("; words\ntoggle = f7\nhold=f6\nfov=70\nfov_offset=-5\nmax_distance=off\nmax_turn=40\nsmoothing=0.4\nmouse_invert_y=on\n"
		"path=on\npath_save=f5\npath_load=f8\npath_place=view\nshot=crane\nshot_speed=-2.5\nslow=alt\nforward=w\npad=on\npad_chord=lb+rb\npad_zoom_in=off\n");
	CHECK(s.keys[Toggle]==VK_F7 && s.fov==70 && s.fovOffset==-5 && !s.maxDistance && s.maxTurn==40 && s.speeds.invert && s.keys[PathSave]==VK_F5 &&
		s.pathHere && s.shot==ShotKind::Crane && s.shot_speed()==-2.5f && s.keys[Slow]==VK_MENU && s.keys[Forward]=='W' && s.buttons.chord[0]==Pad::LB &&
		s.buttons.buttons[Pad::ZoomIn]==Pad::Off && s.lens() && s.free_camera());
	std::string error;
	CHECK(parse_settings("\xef\xbb\xbf[camera]\r\ntoggle=f7\r\n",error));
	CHECK(d.take==Take::Everything && settings("take_input=off\n").take==Take::Nothing && settings("take_input=keys\n").take==Take::Keys);
	CHECK(d.noFade==NoFade::Off && settings("no_fade=camera\n").noFade==NoFade::Camera && settings("no_fade=on\n").noFade==NoFade::Always);
	for (const char *bad:{"","[camera\n","[camera]\ntoggle","[camera]\ntoggle=f10","[camera]\ntoggle=nokey","[camera]\nfov=5","[camera]\nfov=nan",
			"[camera]\nmax_distance=0","[camera]\nspeed=1","[camera]\nforward=a\nback=a","[camera]\nhold=f6\nhold=f7","[camera]\npad_move=right",
			"[camera]\npad_fast=lb","[camera]\nfollow=yes","[camera]\nshot=dolly","[camera]\npath_target_fov=151","[camera]\ntake_input=mouse","x=1\n[camera]"}) {
		error.clear();
		if (parse_settings(bad,error) || error.empty()) {
			++failures;
			std::printf("FAILED: accepted \"%s\"\n",bad);
		}
	}
	parse_settings("[camera]\n; one\nspeed=3\n",error);
	CHECK(error=="line 3: unknown key speed");
}

static void flying() {
	Stage t("toggle=f7\nhold=f6\nturn_with_game=on\nmove_speed=2\nmax_distance=8\n");
	// Off, the picture is the game's.
	CHECK(apart(t.step(),t.base())==0 && !t.rig.on());
	t.on();
	CHECK(t.rig.driving() && apart(t.last,t.base())<1e-4f);
	// A second at two metres a second, along the view.
	const auto from=t.last;
	for (int i=0;i<60;++i) t.step(ahead());
	CHECK(approx(rotate(conjugate(from.rotation),between(from.position,t.last.position)),{0,0,2},2e-2f));
	// The game's camera turns: so does this one, on the spot.
	const auto before=t.last;
	const auto old=t.game;
	t.game=eye_at(12345,-6789,500,50,-4,0);
	t.step();
	const auto a=angles(before.rotation),b=angles(t.last.rotation);
	CHECK(approx(wrap(b.yaw-a.yaw),20,2e-2) && approx(b.pitch-a.pitch,-6,2e-2) && apart(before,t.last)<1e-3f);
	// Held, the camera stays and the game turns on its own.
	Buttons hold;
	hold.switches=HoldKey;
	t.step(hold);
	const auto rest=t.last;
	t.game=old;
	for (int i=0;i<30;++i) t.step(ahead());
	CHECK(t.rig.held() && apart(rest,t.last)<1e-5f && std::abs(dot(rest.rotation,t.last.rotation))>1-1e-6f);
	t.step(hold);
	t.step();
	CHECK(t.rig.driving());
	// Another program comes to the front. What is held on returning means nothing.
	Buttons gone,toggle;
	gone.away=true;
	toggle.switches=ToggleKey;
	for (int i=0;i<3;++i) t.step(gone);
	CHECK(t.rig.driving());
	t.step(toggle);
	CHECK(t.rig.driving());
	Stage idle("toggle=f7\n");
	idle.step(gone);
	idle.step();
	CHECK(!idle.rig.on());
	Buttons reset;
	reset.reset=true;
	t.step(reset);
	CHECK(apart(t.last,t.base())<1e-3f);
	// Zoom: a held key multiplies, and the lens keeps the shape of the picture.
	Buttons zoom;
	zoom.input.zoom=1;
	for (int i=0;i<60;++i) t.step(zoom);
	CHECK(approx(half_tan(50)/half_tan(t.last.fov),std::pow(1.1,10),1e-2));
	Buttons off;
	off.switches=ToggleKey;
	t.step(off);
	CHECK(!t.rig.on() && apart(t.last,t.base())==0 && t.last.fov==t.base().fov);
}

static void limits() {
	Stage t("toggle=f7\nmove_speed=20\nmax_distance=8\nfast=off\n");
	t.on();
	float last=0,step=1e9f;
	bool eased=true;
	for (int i=0;i<600;++i) {
		t.step(ahead());
		const float now=t.rig.away;
		// Never outside, never backwards, ever smaller steps near the end.
		eased=eased && now<=8.0005f && now>=last-1e-4f && (now<6.5f || now-last<=step+1e-3f);
		step=now-last;
		last=now;
	}
	CHECK(eased && last>7.99f);
	// It turns back at once: nothing was wound up beyond the limit.
	t.step(ahead(0,-1),.1f);
	CHECK(t.rig.away<6.2f);
	for (int i=0;i<600;++i) t.step(ahead());
	// The character walks away: the view is taken along, without a jump.
	float most=0;
	auto was=t.last;
	for (int i=0;i<300;++i) {
		t.walk(-9,2,0);
		t.step();
		most=std::max(most,apart(was,t.last));
		was=t.last;
		CHECK(t.rig.away<8.2f);
	}
	CHECK(most<.12f);
	// Whatever the frame rate, the same way out.
	float end[2];
	for (int k=0;k<2;++k) {
		Stage u("toggle=f7\nmove_speed=6\nmax_distance=8\n");
		u.on();
		for (int i=0;i<(k?150:30);++i) u.step(ahead(),k?.01f:.05f);
		end[k]=u.rig.away;
	}
	CHECK(approx(end[0],end[1],.02));
	// Turning is bound in the same way, off by default.
	Stage r("toggle=f7\nmax_turn=40\nturn_with_game=off\n");
	r.on();
	Buttons b;
	b.input.stick={1,0};
	for (int i=0;i<600;++i) r.step(b);
	CHECK(r.rig.turned<40.1f && r.rig.turned>39);
	b.input.stick={-1,0};
	for (int i=0;i<20;++i) r.step(b);
	CHECK(r.rig.turned<25);
	Stage f("toggle=f7\nturn_with_game=off\n");
	f.on();
	b.input.stick={1,0};
	for (int i=0;i<120;++i) f.step(b);
	CHECK(f.rig.turned>150);
	std::printf("limits: %.3f m of 8 after a long flight out, %.3f m in the longest step while dragged along at 5.5 m/s\n",last,most);
}

static void following() {
	for (const bool known:{false,true}) {
		Stage t("toggle=f7\nfollow=on\nmove_speed=2\n");
		t.subjectKnown=known;
		t.subject=t.base().position;
		t.on();
		for (int i=0;i<60;++i) t.step(ahead());
		const auto offset=between(t.base().position,t.last.position);
		for (int i=0;i<100;++i) {
			t.walk(5,-3,1);
			t.subject=t.base().position;
			t.step();
		}
		CHECK(approx(between(t.base().position,t.last.position),offset,2e-2f));
	}
	Stage t("toggle=f7\nmove_speed=2\n");
	t.on();
	for (int i=0;i<30;++i) t.step(ahead());
	const auto rest=t.last;
	for (int i=0;i<60;++i) {
		t.walk(2,0,0);
		t.step();
	}
	CHECK(apart(rest,t.last)<1e-3f);
}

static void smoothing() {
	Stage t("toggle=f7\nsmoothing=1\nmove_speed=2\nturn_with_game=off\n");
	t.on();
	const auto from=t.last;
	for (int i=0;i<30;++i) t.step(ahead());
	const float during=apart(from,t.last);
	CHECK(during>.1f && during<.7f);
	for (int i=0;i<600;++i) t.step();
	CHECK(approx(apart(from,t.last),1,2e-2));
}

static void paths() {
	Stage t("toggle=f7\npath=on\npath_segment=1\npath_ease=off\nmove_speed=3\nturn_with_game=off\nmax_distance=off\n");
	t.on();
	Buttons add,play,clear;
	add.pathAdd=play.pathPlay=clear.pathClear=true;
	std::vector<WorldPose> marks;
	for (int k=0;k<4;++k) {
		t.step(add);
		CHECK(t.rig.notice==Rig::Notice::Added);
		marks.push_back(t.last);
		Buttons b=ahead(k%2?1.f:-.4f,1);
		b.input.stick={.5f,.1f};
		b.input.zoom=.2f;
		for (int i=0;i<60;++i) t.step(b);
	}
	CHECK(t.rig.keyframes()==4);
	t.step(play);
	CHECK(t.rig.playing() && apart(t.last,marks[0])<.15f);
	float nearest[4]{9,9,9,9};
	for (int i=0;i<400 && t.rig.playing();++i) {
		t.step({},.01f);
		for (int k=0;k<4;++k) nearest[k]=std::min(nearest[k],apart(t.last,marks[size_t(k)]));
	}
	CHECK(!t.rig.playing() && nearest[1]<.05f && nearest[2]<.05f && apart(t.last,marks[3])<1e-3f);
	// Saved and loaded, in another place of the same world.
	const auto text=format_path(t.rig.keys());
	const auto read=parse_path(text);
	CHECK(read && read->size()==4);
	if (read) for (size_t k=0;k<4;++k) CHECK(apart((*read)[k],marks[k])<2e-3f && std::abs(dot((*read)[k].rotation,marks[k].rotation))>1-1e-6f && approx((*read)[k].fov,marks[k].fov,1e-3));
	t.step(clear);
	CHECK(!t.rig.keyframes());
	CHECK(t.rig.load(*read) && t.rig.keyframes()==4);
	for (size_t k=0;k<4;++k) CHECK(apart(t.rig.keys()[k],marks[k])<2e-3f);
	// Keyframes stay in the world when the camera starts again elsewhere.
	Buttons off;
	off.switches=ToggleKey;
	t.step(off);
	t.step();
	t.walk(500000,-200000,1000);
	t.on();
	for (size_t k=0;k<4;++k) CHECK(apart(t.rig.keys()[k],marks[k])<5e-3f);
	// path_place=view brings a path from another world here, upright.
	Stage v("toggle=f7\npath=on\npath_place=view\n");
	v.on();
	v.rig.load(*parse_path("BE_CAMERA_PATH 1\r\n5000 100 5000 0 0 0 1 45\r\n5000,101,5002,\t0,0,0,1,50\r\n"));
	const auto keys=v.rig.keys();
	CHECK(keys.size()==2 && apart(keys[0],v.last)<1e-3f && approx(keys[1].position.y-keys[0].position.y,1,1e-3) && approx(apart(keys[0],keys[1]),std::sqrt(5.),1e-3));
	const auto way=between(keys[0].position,keys[1].position);
	CHECK(approx(std::atan2(way.x,way.z)*180/pi,angles(v.last.rotation).yaw,.05));
	for (const char *bad:{"","; nothing\n","BE_CAMERA_PATH 2\n0 0 0 0 0 0 1 60\n","0 0 0 0 0 0 1\n","0 0 0 0 0 0 1 60 5\n","0 0 0 0 0 0 0 60\n",
			"0 0 0 0 0 0 1 151\n","0 0 nan 0 0 0 1 60\n","1e30 0 0 0 0 0 1 60\n","0 0 0 0 0 0 1 60x\n"}) CHECK(!parse_path(bad));
	// A dolly zoom keeps the subject's size.
	Stage z("toggle=f7\npath=on\npath_mode=dolly_zoom\npath_subject_distance=4\npath_target_fov=25\npath_segment=1\nmax_distance=off\n");
	z.on();
	z.step(add);
	const auto subject=z.last.position+rotate(z.last.rotation,{0,0,4});
	const float size=4*half_tan(z.last.fov);
	z.step(play);
	bool steady=true;
	for (int i=0;i<200 && z.rig.playing();++i) {
		z.step({},.01f);
		steady=steady && approx(length(between(z.last.position,subject))*half_tan(z.last.fov),size,1e-2);
	}
	CHECK(steady && approx(z.last.fov,25,1e-2));
}

static void circling() {
	Stage t("toggle=f7\nshot=orbit\nshot_speed=90\nturn_with_game=off\nmax_distance=off\n");
	t.subjectKnown=true;
	t.subject=t.base().position+rotate(t.base().rotation,{0,0,4})+Vec3{0,-1.2f,0};
	t.on();
	Buttons go;
	go.shot=true;
	const auto head=t.subject+Vec3{0,1.2f,0};
	const float radius=length(between(t.last.position,head));
	t.step(go);
	CHECK(t.rig.notice==Rig::Notice::ShotOn);
	bool round=true;
	for (int i=0;i<240;++i) {
		t.step({},1/60.f);
		const auto way=between(t.last.position,head);
		round=round && approx(length(way),radius,1e-2);
		if (i>60) round=round && dot(rotate(t.last.rotation,{0,0,1}),way*(1/length(way)))>.9999f;
	}
	CHECK(round);
	// Without a known character the point ahead of the game's camera will do.
	Stage u("toggle=f7\nshot=crane\nshot_speed=1\nshot_seconds=2\nsubject_distance=3\nturn_with_game=off\n");
	u.on();
	const auto from=u.last;
	const auto ahead3=u.last.position+rotate(u.last.rotation,{0,0,3});
	u.step(go);
	for (int i=0;i<200 && u.rig.playing();++i) u.step();
	const auto way=between(u.last.position,ahead3);
	CHECK(approx(u.last.position.y-from.position.y,1.4,3e-2) && dot(rotate(u.last.rotation,{0,0,1}),way*(1/length(way)))>.9999f);
}

static void around_and_by_hand() {
	// Four presses lead once around the point four metres ahead of the game's camera, and stop at each quarter.
	Stage t("toggle=f7\nturn_with_game=off\nmax_distance=off\naround=f9\n");
	t.on();
	const auto start=t.last;
	const auto target=start.position+rotate(start.rotation,{0,0,4});
	Buttons press;
	press.around=true;
	for (int quarter=1;quarter<=4;++quarter) {
		t.step(press);
		// Pressed again on the way, it does not stop or begin anew.
		for (int i=0;i<30;++i) t.step();
		t.step(press);
		for (int i=0;i<90;++i) t.step();
		CHECK(!t.rig.playing());
		const auto to=between(target,t.last.position);
		const auto from=between(target,start.position);
		const float turned=std::atan2(to.x,to.z)*180/pi-std::atan2(from.x,from.z)*180/pi;
		CHECK(std::abs(wrap(turned-90.f*float(quarter)))<.1f && approx(length(to),4,1e-2));
		const auto ahead=rotate(t.last.rotation,{0,0,1}),wanted=between(t.last.position,target);
		CHECK(dot(ahead,wanted)/length(wanted)>.99999f);
	}
	// By hand: never far off, never still, and never in what the controls work with.
	Stage h("toggle=f7\nturn_with_game=off\nshake=1\npath=on\n");
	h.on();
	const auto still=from_unreal(h.game);
	float most=0,way=0,least=1e9f;
	auto before=h.last;
	for (int i=0;i<60*60;++i) {
		h.step();
		const float off=2*std::acos(std::min(std::abs(dot(h.last.rotation,still.rotation)),1.f))*180/pi;
		const float moved=2*std::acos(std::min(std::abs(dot(h.last.rotation,before.rotation)),1.f))*180/pi;
		most=std::max(most,off);
		way=std::max(way,apart(h.last,still));
		if (i>60) least=std::min(least,std::max(moved,apart(h.last,before)*100));
		CHECK(moved<.2f);
		before=h.last;
	}
	std::printf("by hand: up to %.2f degrees and %.1f cm\n",most,way*100);
	CHECK(most>.5f && most<1.2f && way>.005f && way<.03f && least>0);
	Buttons add;
	add.pathAdd=true;
	h.step(add);
	CHECK(h.rig.keys().size()==1 && apart(h.rig.keys()[0],still)<1e-4f);
}

static void outside() {
	Stage t("toggle=f7\nfov=70\nmax_distance=8\n");
	// Without a free camera, the lens alone.
	t.step();
	CHECK(apart(t.last,t.base())==0 && t.last.fov==70);
	// Another module's camera, bent to the limit but not cut off.
	t.outside=t.base();
	t.outside->position=t.outside->position+Vec3{3,1,0};
	t.outside->fov=30;
	t.step();
	CHECK(apart(t.last,*t.outside)<1e-5f && t.last.fov==30);
	float last=0;
	bool rising=true;
	for (int i=0;i<200;++i) {
		t.outside->position=t.base().position+Vec3{i*.2f,0,0};
		t.step();
		rising=rising && t.rig.away>=last-1e-4f && t.rig.away<=8.0005f;
		last=t.rig.away;
	}
	CHECK(rising && last>7.999f);
	// The free camera takes over from where that one is, and hands back.
	t.outside->position=t.base().position+Vec3{2,0,1};
	t.step();
	const auto was=t.last;
	t.on();
	CHECK(apart(was,t.last)<2e-2f && t.rig.on());
	Buttons off;
	off.switches=ToggleKey;
	t.step(off);
	CHECK(apart(t.last,*t.outside)<1e-5f);
}

int main() {
	axes();
	parsing();
	flying();
	limits();
	following();
	smoothing();
	paths();
	circling();
	outside();
	around_and_by_hand();
	std::printf(failures?"%d failures\n":"camera rig: all passed\n",failures);
	return failures!=0;
}
