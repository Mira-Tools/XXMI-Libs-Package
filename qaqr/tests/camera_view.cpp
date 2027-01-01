// The View constants: finding them, writing them for another camera, and
// following the main view from frame to frame. No graphics device.
//   cl /std:c++20 /EHsc /O2 /MT camera_view.cpp
#include "../../DirectX11/Mira/CameraView.cpp"
#include "../../DirectX11/Mira/CameraFrames.cpp"
#include "camera_unreal.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <numeric>

using namespace Mira::Camera;
using unreal::Rng;
using unreal::uniform;

static int failures;
#define CHECK(x,...) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: ",__FILE__,__LINE__);std::printf(__VA_ARGS__);std::printf("\n");}} while (0)

struct Scene {
	unreal::Camera now,before;
	std::vector<int> order,gaps;
	size_t size{};
	int frame{};
	bool taa=true,zoom=false;
	double speed=1;
	unreal::Buffer buffer(Rng &rng) const {return unreal::lay_out(unreal::view(now,before,frame,rng),order,gaps,size,rng);}
	void advance(Rng &rng) {
		before=now;
		++frame;
		now.yaw+=uniform(rng,-2,2)*speed;
		now.pitch=std::clamp(now.pitch+uniform(rng,-1,1)*speed,-80.,80.);
		for (auto &x:now.at) x+=float(uniform(rng,-9,9)*speed);
		if (zoom) now.horizontal=std::clamp(now.horizontal+uniform(rng,-1,1),25.,120.);
		unreal::jitter(now,frame,taa);
	}
};
static const int sizes[][2]={{1280,720},{1707,960},{1920,1080},{2560,1080},{2560,1440},{3440,1440},{3840,2160},{1365,768},{5120,1440}};
static Scene make(Rng &rng,bool shuffled,bool taa) {
	Scene s;
	const auto &size=sizes[rng()%std::size(sizes)];
	s.now.width=size[0];
	s.now.height=size[1];
	s.now.horizontal=uniform(rng,30,110);
	s.now.yaw=uniform(rng,-180,180);
	s.now.pitch=uniform(rng,-60,40);
	if (rng()%4==0) s.now.roll=uniform(rng,-20,20);
	s.now.nearPlane=rng()%2?10.f:float(uniform(rng,.5,5));
	const double reach=std::pow(10,uniform(rng,3,6));
	for (auto &x:s.now.at) x=float(uniform(rng,-reach,reach));
	s.taa=taa;
	unreal::jitter(s.now,0,taa);
	s.before=s.now;
	const auto count=unreal::view(s.now,s.before,0,rng).size();
	s.order.resize(count);
	std::iota(s.order.begin(),s.order.end(),0);
	if (shuffled) std::shuffle(s.order.begin(),s.order.end(),rng);
	s.gaps.resize(count);
	for (auto &g:s.gaps) g=shuffled?int(rng()%4):rng()%8==0;
	// A pool hands out powers of two.
	if (rng()%2) s.size=512;
	return s;
}

static double microseconds(std::chrono::steady_clock::duration d) {return std::chrono::duration<double,std::micro>(d).count();}

// Learns a scene. Returns the frames it took, 0 when it never did.
static int learn(Learner &learner,Scene &s,Rng &rng,int limit,double *cost=nullptr) {
	for (int i=1;i<=limit;++i) {
		s.advance(rng);
		const auto b=s.buffer(rng);
		const auto t=std::chrono::steady_clock::now();
		if (looks_like_view(b.data(),b.rows.size())) learner.offer(b.data(),b.rows.size());
		learner.commit();
		if (cost) *cost=std::max(*cost,microseconds(std::chrono::steady_clock::now()-t));
		if (learner.layout()) return i;
	}
	return 0;
}

// Lenses that never differed in what was seen may stand for each other.
static bool alike(Field a,Field b,bool taa,bool zoom) {
	auto kind=[&](Field f) {
		switch (f) {
		case Field::ViewToClipNoAA: return taa?1:0;
		case Field::PrevViewToClip: return zoom || taa?2:0;
		case Field::ViewToClip: return 0;
		case Field::ClipToView: return 3;
		case Field::PrevClipToView: return zoom || taa?4:3;
		case Field::FieldOfView: return zoom?5:6;
		case Field::PrevFieldOfView: return 6;
		default: return 7+int(f);
		}
	};
	return kind(a)==kind(b);
}
static void recognition() {
	for (int mode=0;mode<6;++mode) {
		const bool taa=mode<3,shuffled=mode%3!=0,zoom=mode%3==2;
		int found=0,slots=0,right=0,same=0,wrong=0,missed=0,most=0,later=0;
		constexpr int runs=250;
		double cost=0,frames=0;
		std::map<std::string,int> errors;
		for (int run=0;run<runs;++run) {
			Rng rng(run*7919+mode);
			auto s=make(rng,shuffled,taa);
			s.zoom=zoom;
			Learner learner;
			const auto t=std::chrono::steady_clock::now();
			const int took=learn(learner,s,rng,60);
			cost+=microseconds(std::chrono::steady_clock::now()-t);
			if (!took) {
				++errors["not found, missing "+learner.progress().missing];
				continue;
			}
			++found;
			frames+=took;
			most=std::max(most,took);
			const auto b=s.buffer(rng);
			const auto &layout=*learner.layout();
			for (const auto &[row,field]:b.truth) {
				++slots;
				const auto at=std::find_if(layout.slots.begin(),layout.slots.end(),[&](auto &x) {return x.row==row;});
				if (at==layout.slots.end()) {
					++missed;
					++errors[std::string("missed ")+name_of(field)];
				} else if (at->field==field) ++right;
				else if (alike(field,at->field,taa,zoom)) ++same;
				else {
					++wrong;
					++errors[std::string(name_of(field))+" taken for "+name_of(at->field)];
				}
			}
			for (const auto &x:layout.slots)
				if (std::none_of(b.truth.begin(),b.truth.end(),[&](auto &t) {return t.first==x.row;})) {
					++wrong;
					++errors[std::string("nothing taken for ")+name_of(x.field)];
				}
			// The lens starts to move only after the layout is known.
			s.zoom=true;
			for (int i=0;i<3;++i) s.advance(rng);
			View v;
			const auto z=s.buffer(rng);
			later+=read(layout,z.data(),z.rows.size(),v);
		}
		std::printf("recognition: %s order, anti-aliasing %s, field of view %s: %d of %d layouts in %.1f frames, at most %d;\n"
			"  %d of %d fields right, %d the same thing in all that was seen, %d missed, %d wrong; %d still fit once the lens moves; %.0f us a frame\n",
			shuffled?"any":"public",taa?"on":"off",zoom?"moving":"fixed",found,runs,frames/std::max(found,1),most,right,slots,same,missed,wrong,later,cost/std::max(frames,1.));
		for (const auto &[what,n]:errors) std::printf("  %d x %s\n",n,what.c_str());
		CHECK(found==runs && !wrong && !missed && (shuffled || later==runs),"recognition");
	}
}

// What a game may do to the structure, and how it may move.
static void doubts() {
	Rng rng(21);
	// A field that the motion vectors need is gone: say so and stay away.
	for (const Field gone:{Field::ClipToPrevClip,Field::SVPositionToTranslatedWorld,Field::PreViewTranslation}) {
		auto s=make(rng,false,true);
		Learner learner;
		for (int i=0;i<60;++i) {
			s.advance(rng);
			auto b=s.buffer(rng);
			for (const auto &[row,f]:b.truth) if (f==gone)
				for (size_t r=size_t(row);r<size_t(row)+(gone==Field::PreViewTranslation?1u:4u);++r) b.rows[r]={1.f,2.f,3.f,float(r)};
			learner.offer(b.data(),b.rows.size());
			learner.commit();
		}
		const auto p=learner.progress();
		std::printf("doubts: without %s: %s after %u frames, missing: %s\n",name_of(gone),learner.layout()?"found":"not found",p.frames,p.missing.c_str());
		CHECK(!learner.layout(),"an incomplete View is used");
	}
	// The shape of the game's View, by the shaders that are published: one
	// more matrix and one more vector, 367 rows, in a buffer of 512.
	for (const auto extra:{unreal::Extra::Product,unreal::Extra::Strange}) {
		int right=0,wrong=0,ready=0,told=0;
		for (int run=0;run<50;++run) {
			auto s=make(rng,false,true);
			const auto count=unreal::view(s.now,s.before,0,rng,extra).size();
			std::vector<int> order(count),gaps(count);
			std::iota(order.begin(),order.end(),0);
			Learner learner;
			unreal::Buffer b;
			for (int i=0;i<40 && !learner.layout();++i) {
				if (i<3) s.speed=0;
				else s.speed=1;
				s.advance(rng);
				b=unreal::lay_out(unreal::view(s.now,s.before,s.frame,rng,extra),order,gaps,512,rng);
				learner.offer(b.data(),b.rows.size());
				learner.commit();
			}
			if (!learner.layout()) continue;
			++ready;
			const auto &slots=learner.layout()->slots;
			for (const auto &[row,f]:b.truth) {
				const auto at=std::find_if(slots.begin(),slots.end(),[&](auto &x) {return x.row==row;});
				++(at!=slots.end() && at->field==f?right:wrong);
			}
			told+=learner.progress().others==(extra==unreal::Extra::Strange?"111":"");
		}
		std::printf("doubts: the game's shape with %s matrix: %d of 50 found, %d fields right, %d wrong, strangers reported rightly %d times\n",
			extra==unreal::Extra::Product?"a known":"an unknown",ready,right,wrong,told);
		CHECK(ready==50 && !wrong && told==50,"the game's shape");
	}
	// A camera that rests, then moves slowly, far from the world's origin.
	int rested=0,slow=0,most=0;
	for (int run=0;run<40;++run) {
		auto s=make(rng,run%2,true);
		s.now.at[0]=600000.f+run;
		Learner learner;
		s.speed=0;
		rested+=learn(learner,s,rng,100)!=0;
		s.speed=.05;
		const int took=learn(learner,s,rng,400);
		slow+=took!=0;
		if (!took) {
			const auto p=learner.progress();
			std::printf("  %u frames, %u turned, %u moved, missing: %s\n",p.frames,p.turned,p.moved,p.missing.c_str());
		}
		most=std::max(most,took);
	}
	std::printf("doubts: a resting camera is learnt from %d times out of 40, a slow one %d times, within %d frames\n",rested,slow,most);
	CHECK(!rested && slow==40,"resting and slow cameras");
}

// Constants of other kinds, none of which may pass for a View.
static std::vector<std::array<float,4>> foreign(Rng &rng,int kind,const unreal::Camera &c) {
	std::vector<std::array<float,4>> o;
	auto f=[&](double low,double high) {return float(uniform(rng,low,high));};
	auto put=[&](const unreal::Mat &m) {for (auto &r:m.v) o.push_back({r[0],r[1],r[2],r[3]});};
	auto thing=[&] {
		unreal::Camera t;
		t.yaw=f(-180,180);
		t.pitch=f(-80,80);
		t.roll=f(-180,180);
		auto m=t.view();
		const float scale=rng()%2?1:f(.2,3);
		for (int i=0;i<3;++i) for (int j=0;j<3;++j) m.v[i][j]*=scale;
		for (int j=0;j<3;++j) m.v[3][j]=f(-1e5,1e5);
		return m;
	};
	switch (kind) {
	case 0: // noise of every size
		for (int i=0;i<320;++i) {
			const double s=std::pow(10,uniform(rng,-3,5));
			o.push_back({f(-s,s),f(-s,s),f(-s,s),rng()%4?f(-s,s):float(rng()%2)});
		}
		break;
	case 1: { // a primitive: places, now and before, and their inverses
		const auto m=thing();
		put(m);
		put(thing());
		put(m);
		put(thing());
		for (int i=0;i<12;++i) o.push_back({f(-1e4,1e4),f(-1e4,1e4),f(-1e4,1e4),float(rng()%2)});
		break;
	}
	case 2: // bones
		for (int i=0;i<256;++i) {
			const auto m=unreal::transposed(thing());
			for (int r=0;r<3;++r) o.push_back({m.v[r][0],m.v[r][1],m.v[r][2],m.v[r][3]});
		}
		break;
	case 3: { // a shadow map: parallel projection
		const auto m=thing();
		const unreal::Mat ortho{{{f(1e-4,1e-2),0,0,0},{0,f(1e-4,1e-2),0,0},{0,0,f(1e-6,1e-4),0},{f(-1,1),f(-1,1),f(0,1),1}}};
		put(m*ortho);
		put(ortho);
		for (int i=0;i<60;++i) o.push_back({f(-1,1),f(-1,1),0,0});
		break;
	}
	case 4: // interface: pixels to clip space
		put({{{2/f(800,4000),0,0,0},{0,-2/f(600,3000),0,0},{0,0,1,0},{-1,1,0,1}}});
		for (int i=0;i<70;++i) o.push_back({f(0,1),f(0,1),f(0,1),1});
		break;
	case 5: { // a camera without the rest of a View: another pass's own numbers
		const unreal::Products p(c);
		put(p.twc);
		put(p.p);
		put(p.pi);
		for (int i=0;i<60;++i) o.push_back({f(-1,1),f(-1,1),f(0,1),f(0,1)});
		break;
	}
	default: // zeros, ones and unit axes
		for (int i=0;i<320;++i) o.push_back({float(rng()%2),float(rng()%2),float(rng()%2),float(rng()%2)});
	}
	return o;
}

static void strangers() {
	Rng rng(3);
	auto s=make(rng,false,true);
	Learner known;
	learn(known,s,rng,60);
	CHECK(known.layout(),"no layout to test with");
	if (!known.layout()) return;
	const char *kinds[]={"noise","primitive","bones","shadow map","interface","lone camera","zeros and ones"};
	for (int kind=0;kind<7;++kind) {
		constexpr int runs=20000;
		int looked=0,learnt=0,read_as=0;
		for (int i=0;i<runs;++i) {
			auto b=foreign(rng,kind,s.now);
			auto *rows=reinterpret_cast<const Row *>(b.data());
			if (looks_like_view(rows,b.size())) {
				++looked;
				if (looked<200) {
					Learner fresh;
					learnt+=fresh.offer(rows,b.size())>12;
				}
			}
			b.resize(512);
			View v;
			read_as+=read(*known.layout(),reinterpret_cast<const Row *>(b.data()),b.size(),v);
		}
		std::printf("strangers: %-14s %d: %d hold a projection, %d would be learnt from, %d read as a View\n",kinds[kind],runs,looked,learnt,read_as);
		CHECK(!learnt && !read_as,"%s taken for a View",kinds[kind]);
	}
	// The View of a shadow: the main one, with the light's view in one place.
	int read_as=0;
	for (int i=0;i<2000;++i) {
		s.advance(rng);
		auto b=s.buffer(rng);
		auto light=s.now;
		light.yaw+=uniform(rng,5,300);
		light.pitch=-50;
		const auto m=light.view();
		for (const auto &[row,field]:b.truth) {
			if (field==Field::TranslatedWorldToView) std::memcpy(b.rows[size_t(row)].data(),m.v,64);
			if (field==Field::ViewToTranslatedWorld) std::memcpy(b.rows[size_t(row)].data(),unreal::transposed(m).v,64);
			// Only the first of the pair is the light's.
			break;
		}
		std::memcpy(b.rows[size_t(b.row_of(Field::TranslatedWorldToView))].data(),m.v,64);
		std::memcpy(b.rows[size_t(b.row_of(Field::ViewToTranslatedWorld))].data(),unreal::transposed(m).v,64);
		View v;
		read_as+=read(*known.layout(),b.data(),b.rows.size(),v);
	}
	std::printf("strangers: shadow view    2000: %d read as the main View\n",read_as);
	CHECK(!read_as,"a shadow's View passes");
}

using M=double[4][4];
static void load(const Row *r,M &m) {for (int i=0;i<4;++i) for (int j=0;j<4;++j) m[i][j]=r[i][j];}
// The largest element of a*b away from the identity, against the size of the
// terms: the share of single precision's own rounding is 6e-8.
static double identity(const Row *a,const Row *b) {
	double worst=0;
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) {
		double sum=0,size=0;
		for (int k=0;k<4;++k) {
			sum+=double(a[i][k])*b[k][j];
			size+=std::abs(double(a[i][k])*b[k][j]);
		}
		worst=std::max(worst,std::abs(sum-(i==j))/std::max(size,1.));
	}
	return worst;
}
static void project(const M &m,const double (&p)[3],double (&out)[3]) {
	double c[4];
	for (int j=0;j<4;++j) c[j]=p[0]*m[0][j]+p[1]*m[1][j]+p[2]*m[2][j]+m[3][j];
	for (int j=0;j<3;++j) out[j]=c[j]/c[3];
}

struct Fixed : Pilot {
	Eye eye;
	bool on=true;
	Eye steer(const View &v,bool) override {return on?eye:v.now;}
};
static Eye elsewhere(const Eye &e,Rng &rng,double reach,double zoom) {
	unreal::Camera c;
	c.yaw=uniform(rng,-180,180);
	c.pitch=uniform(rng,-80,80);
	c.roll=uniform(rng,-40,40);
	const auto m=c.view();
	Eye out=e;
	for (int i=0;i<3;++i) {
		double n=0;
		for (int j=0;j<3;++j) n+=double(m.v[j][i])*m.v[j][i];
		for (int j=0;j<3;++j) out.axis[j][i]=m.v[j][i]/std::sqrt(n);
		out.at[i]=float(e.at[i]+uniform(rng,-reach,reach));
	}
	out.lens.x*=zoom;
	out.lens.y*=zoom;
	return out;
}

static void rewriting() {
	double inverse=0,rotation=0,motion=0,motionNow=0,depth=0,reread=0,places=0;
	int views=0;
	for (int run=0;run<60;++run) {
		Rng rng(run+1000);
		auto s=make(rng,run%2,run%3!=0);
		s.zoom=true;
		Learner learner;
		learn(learner,s,rng,60);
		CHECK(learner.layout(),"no layout");
		if (!learner.layout()) return;
		const auto &layout=*learner.layout();
		const bool far=std::abs(s.now.at[0])>2e5;
		for (int i=0;i<40;++i) {
			s.advance(rng);
			auto b=s.buffer(rng);
			const auto original=b.rows;
			View game;
			Field odd{};
			const bool ok=read(layout,b.data(),b.rows.size(),game,&odd);
			CHECK(ok,"the game's own View does not read: %s",name_of(odd));
			if (!ok) return;
			// Written for its own camera, nothing moves by more than rounding.
			auto shown=game;
			shown.now=elsewhere(game.now,rng,800,uniform(rng,.5,2));
			shown.before=elsewhere(shown.now,rng,3,1.02);
			std::memcpy(shown.before.axis,shown.now.axis,sizeof shown.now.axis);
			shown.before.lens.jx=game.before.lens.jx;
			shown.before.lens.jy=game.before.lens.jy;
			write(layout,b.data(),game,shown);
			++views;
			View again;
			const bool back=read(layout,b.data(),b.rows.size(),again,&odd);
			CHECK(back,"a rewritten View does not read: %s",name_of(odd));
			if (!back) return;
			auto at=[&](Field f) {return b.data()+b.row_of(f);};
			for (const auto &[x,y]:{std::pair{Field::TranslatedWorldToClip,Field::ClipToTranslatedWorld},std::pair{Field::ViewToClip,Field::ClipToView},
					std::pair{Field::TranslatedWorldToView,Field::ViewToTranslatedWorld},std::pair{Field::PrevTranslatedWorldToView,Field::PrevViewToTranslatedWorld},
					std::pair{Field::PrevViewToClip,Field::PrevClipToView},std::pair{Field::WorldToClip,Field::ClipToWorld},std::pair{Field::PrevWorldToClip,Field::PrevClipToWorld}})
				inverse=std::max(inverse,identity(at(x),at(y)));
			for (int a=0;a<3;++a) for (int c=0;c<3;++c) {
				double sum=0;
				for (int k=0;k<3;++k) sum+=double(at(Field::TranslatedWorldToView)[a][k])*at(Field::TranslatedWorldToView)[c][k];
				rotation=std::max(rotation,std::abs(sum-(a==c)));
			}
			for (int k=0;k<3;++k) places=std::max(places,std::abs(double(at(Field::WorldCameraOrigin)[0][k])+at(Field::PreViewTranslation)[0][k]));
			// Points of the world: where they are, where they were, and what
			// ClipToPrevClip says about it, in pixels.
			M now,before,clip,sv;
			load(at(Field::TranslatedWorldToClip),now);
			load(at(Field::PrevTranslatedWorldToClip),before);
			load(at(Field::ClipToPrevClip),clip);
			load(at(Field::SVPositionToTranslatedWorld),sv);
			const auto &o=*at(Field::PreViewTranslation),&p=*at(Field::PrevPreViewTranslation);
			for (int k=0;k<20;++k) {
				double x=uniform(rng,-.9,.9)/shown.now.lens.x,y=uniform(rng,-.9,.9)/shown.now.lens.y,z=std::pow(10,uniform(rng,1.5,5)),t[3],u[3];
				for (int a=0;a<3;++a) {
					t[a]=z*(x*shown.now.axis[a][0]+y*shown.now.axis[a][1]+shown.now.axis[a][2]);
					u[a]=t[a]-o[a]+p[a];
				}
				double a[3],c[3],d[3];
				project(now,t,a);
				project(before,u,c);
				// The motion vectors of still things leave the jitter out.
				const double q[3]{a[0]-game.now.lens.jx,a[1]-game.now.lens.jy,a[2]};
				project(clip,q,d);
				const double px=std::hypot((d[0]+game.before.lens.jx-c[0])*s.now.width/2,(d[1]+game.before.lens.jy-c[1])*s.now.height/2);
				(far?motion:motionNow)=std::max(far?motion:motionNow,px);
				depth=std::max(depth,std::abs(d[2]-c[2])/std::max(c[2],1e-9));
				const double pixel[3]{(a[0]+1)*s.now.width/2,(1-a[1])*s.now.height/2,a[2]};
				double w[3];
				project(sv,pixel,w);
				for (int e=0;e<3;++e) reread=std::max(reread,std::abs(w[e]-t[e])/z);
			}
			// Everything else is as it was.
			for (size_t r=0;r<b.rows.size();++r) {
				const bool ours=std::any_of(layout.slots.begin(),layout.slots.end(),[&](auto &x) {
					return r>=x.row && r<size_t(x.row)+4;
				});
				if (!ours && std::memcmp(&b.rows[r],&original[r],16)) CHECK(false,"row %zu changed",r);
			}
		}
	}
	std::printf("rewriting: %d views; inverses within %.1e of the terms, rotation %.1e, origin against its opposite %g,\n"
		"  pixel to world %.1e of the depth, motion vectors within %.4f px near the origin and %.4f px kilometres away, depth %.1e\n",
		views,inverse,rotation,places,reread,motionNow,motion,depth);
	CHECK(inverse<1e-5 && rotation<1e-6 && places==0 && reread<1e-5 && motion<.05 && motionNow<.05,"rewriting is not consistent");
}

// A frame's worth of a game: the main view several times, shadows, a
// reflection probe, a character screen.
static void frames() {
	Rng rng(77);
	auto s=make(rng,false,true);
	s.size=512;
	Learner learner;
	s.now.width=2560;
	s.now.height=1440;
	learn(learner,s,rng,60);
	CHECK(learner.layout(),"no layout");
	if (!learner.layout()) return;
	const auto &layout=*learner.layout();
	auto probe=s,screen=s;
	probe.now.width=probe.now.height=128;
	probe.now.horizontal=90;
	probe.taa=screen.taa=false;
	screen.now.width=1024;
	screen.now.height=2048;
	screen.now.at[0]+=50000;
	Frames track;
	Fixed pilot;
	pilot.on=false;
	const double aspect=double(s.now.width)/s.now.height;
	int copies=0,mainCopies=0,wrongViews=0,differ=0,untouched=0,mains=0;
	double chain=0;
	Eye lastShown{};
	bool hadShown=false;
	std::vector<std::array<float,4>> first;
	for (int i=0;i<400;++i) {
		// The camera rests now and then, and the free one goes on.
		if (i%50<10) s.speed=0;
		else s.speed=1;
		s.advance(rng);
		probe.advance(rng);
		screen.advance(rng);
		const bool on=i>=60 && i<300;
		pilot.on=on;
		View v;
		auto b=s.buffer(rng);
		if (on && read(layout,b.data(),b.rows.size(),v)) {
			pilot.eye=elsewhere(v.now,rng,50,1.1);
			// A free camera that has not moved yet is the game's but for rounding.
			if (i<80) {
				pilot.eye=v.now;
				pilot.eye.axis[0][0]+=1e-8;
			}
		}
		first.clear();
		bool mainSeen=false;
		for (int copy=0;copy<6;++copy) {
			// Copies differ in numbers that are not the camera's.
			auto mine=b;
			// The last pass draws at half the size.
			if (copy==5) {
				auto half=s;
				half.now.width/=2;
				half.now.height/=2;
				mine=half.buffer(rng);
			}
			mine.rows[size_t(b.row_of(Field::CameraMovement))+3][0]+=float(copy);
			const auto before=mine.rows;
			if (!read(layout,mine.data(),mine.rows.size(),v)) {
				CHECK(false,"own view does not read");
				continue;
			}
			CHECK(!track.ours(v),"the game's own View taken for a written one");
			const auto *f=track.place(v,uint64_t(i*16+copy),pilot);
			++copies;
			if (!f) continue;
			++mainCopies;
			if (f->plain()) {
				++untouched;
				CHECK(!on,"plain while on");
				hadShown=false;
				continue;
			}
			write(layout,mine.data(),f->game,f->shown);
			if (i>=80 && on) CHECK(read(layout,mine.data(),mine.rows.size(),v) && track.ours(v),"a written View is not known again");
			if (first.empty()) first=mine.rows;
			mine.rows[size_t(b.row_of(Field::CameraMovement))+3][0]-=float(copy);
			if (copy && copy<5 && !std::equal(mine.rows.begin(),mine.rows.end(),first.begin(),[&](auto &x,auto &y) {
					return !std::memcmp(&x,&y,16) || &y-&first[0]==b.row_of(Field::CameraMovement)+3;})) ++differ;
			if (!mainSeen) {
				mainSeen=true;
				++mains;
				if (hadShown) for (int k=0;k<3;++k) chain=std::max(chain,std::abs(f->shown.before.at[k]-lastShown.at[k]));
				for (int k=0;hadShown && k<9;++k) chain=std::max(chain,std::abs(f->shown.before.axis[k/3][k%3]-lastShown.axis[k/3][k%3]));
				lastShown=f->shown.now;
				hadShown=true;
			}
		}
		for (auto *other:{&probe,&screen}) {
			auto o=other->buffer(rng);
			if (read(layout,o.data(),o.rows.size(),v) && track.place(v,uint64_t(i*16+10),pilot)) ++wrongViews;
		}
		track.present(aspect);
	}
	std::printf("frames: %d copies of the main view, %d answered, %d other views answered, %d copies of a frame differ,\n"
		"  previous camera within %.1e of the one shown before, %d copies left alone while off, %d frames shown\n",
		copies,mainCopies,wrongViews,differ,chain,untouched,mains);
	CHECK(mainCopies==copies-6 && !wrongViews && !differ && chain==0 && untouched>0,"frames");
	// One frame after switching off carries the last shown camera, then nothing.
	CHECK(mains==241,"%d frames were written, 241 expected",mains);
}

static void carried() {
	Rng rng(5);
	double worstOf[9]{};
	int leftOf[9]{},done=0,left=0,wrongly=0,others=0;
	for (int run=0;run<3000;++run) {
		auto s=make(rng,false,true);
		s.advance(rng);
		const unreal::Products now(s.now);
		View game;
		Learner learner;
		// The numbers a layout would have read.
		auto eye=[](const unreal::Camera &c) {
			Eye e;
			const auto v=c.view(),p=c.lens(true);
			for (int i=0;i<3;++i) {
				e.at[i]=c.at[i];
				for (int j=0;j<3;++j) e.axis[i][j]=v.v[i][j];
			}
			e.lens={p.v[0][0],p.v[1][1],p.v[2][0],p.v[2][1],p.v[2][2],p.v[3][2]};
			return e;
		};
		game.now=eye(s.now);
		game.before=eye(s.before);
		game.rect[0]=2./s.now.width;
		game.rect[1]=-2./s.now.height;
		game.rect[2]=-1;
		game.rect[3]=1;
		// Another camera, given in the same way, so that the truth can be worked out.
		auto other=s.now;
		other.yaw+=uniform(rng,-60,60);
		other.pitch=std::clamp(other.pitch+uniform(rng,-40,40),-85.,85.);
		for (auto &x:other.at) x+=float(uniform(rng,-800,800));
		other.horizontal=std::clamp(other.horizontal*uniform(rng,.7,1.3),20.,120.);
		const unreal::Products then(other);
		View shown=game;
		shown.now=eye(other);
		Carrier carrier;
		carrier.set(game,shown);

		unreal::Camera light;
		light.yaw=uniform(rng,-180,180);
		light.pitch=uniform(rng,-80,-20);
		const float s0=float(uniform(rng,1e-4,2e-3)),half=rng()%2?1.f:.5f;
		const unreal::Mat box{{{s0,0,0,0},{0,-s0*half,0,0},{0,0,float(uniform(rng,1e-5,1e-4)),0},{float(uniform(rng,0,1)),float(uniform(rng,0,1)),.5f,1}}};
		const unreal::Mat screen{{{1,0,0,0},{0,1,0,0},{0,0,0,1},{0,0,s.now.nearPlane,0}}};
		const unreal::Mat pixels{{{2.f/s.now.width,0,0,0},{0,-2.f/s.now.height,0,0},{0,0,1,0},{-1,1,0,1}}};
		const float center[3]{s.now.at[0]+300,s.now.at[1]-200,s.now.at[2]};
		// As GetScreenToShadowMatrix, a decal's and a light function's do it.
		auto beyond=[&](const unreal::Products &p,const unreal::Camera &c,const unreal::Mat &from) {
			return from*p.ctw*unreal::move(c.at[0]-center[0],c.at[1]-center[1],c.at[2]-center[2])*light.view()*box;
		};
		// A spot light's shadow, in a tile of its atlas.
		const float cone=float(uniform(rng,.4,3)),size=rng()%2?.5f:.25f,off=float(uniform(rng,.2,.8)),deep=1/float(uniform(rng,500,5000));
		const unreal::Mat bulb{{{cone,0,0,0},{0,cone,0,0},{0,0,1.01f*deep,1},{0,0,-5*deep,0}}},
			tile{{{size,0,0,0},{0,-size,0,0},{0,0,1,0},{off,off,0,1}}};
		auto lamp=[&](const unreal::Products &p,const unreal::Camera &c) {
			return screen*p.ctw*unreal::move(c.at[0]-center[0],c.at[1]-center[1],c.at[2]-center[2])*light.view()*bulb*tile;
		};
		struct Case {unreal::Mat given,wanted;double reach;} cases[]={
			{beyond(now,s.now,screen),beyond(then,other,screen),0},
			{beyond(now,s.now,pixels),beyond(then,other,pixels),0},
			{now.ctw,then.ctw,0},{now.cw,then.cw,0},{now.wc,then.wc,0},{now.twc,then.twc,0},
			{now.v*now.n,then.v*then.n,0},{now.ni*now.vt,then.ni*then.vt,0},{lamp(now,s.now),lamp(then,other),0},
		};
		for (auto &c:cases) {
			auto m=c.given;
			const auto n=carrier.apply(reinterpret_cast<Row *>(m.v),4);
			const auto which=size_t(&c-cases);
			if (n!=1) {
				++left;
				++leftOf[which];
				continue;
			}
			++done;
			double worst=0;
			for (int i=0;i<4;++i) for (int j=0;j<4;++j) {
				double size=0;
				for (int k=0;k<4;++k) size=std::max(size,double(std::abs(c.wanted.v[k][j])));
				// The third row or column holds the pass's own large offsets.
				worst=std::max(worst,std::abs(double(m.v[i][j])-c.wanted.v[i][j])/std::max(size,1e-12));
			}
			worstOf[which]=std::max(worstOf[which],worst);
		}
		for (int kind=0;kind<7;++kind) if (kind!=5) {
			auto b=foreign(rng,kind,s.now);
			b.resize(std::min<size_t>(b.size(),256));
			++others;
			const bool changed=carrier.apply(reinterpret_cast<Row *>(b.data()),b.size())!=0;
			wrongly+=changed;
			if (changed) std::printf("  changed: kind %d\n",kind);
		}
	}
	std::printf("carried: %d matrices of other constants led through the shown camera, %d not recognised; %d of %d unrelated constants changed\n",
		done,left,wrongly,others);
	const char *cases[]={"screen to shadow","pixel to decal","clip to translated world","clip to world","world to clip","translated world to clip",
		"translated world to clip, no jitter","clip to translated world, no jitter","screen to a lamp's shadow"};
	for (int i=0;i<9;++i) std::printf("  %-36s worst column error %.1e, %d not recognised\n",cases[i],worstOf[i],leftOf[i]);
	CHECK(!left && *std::max_element(std::begin(worstOf),std::end(worstOf))<2e-3 && !wrongly,"carried");
}

static void timing() {
	Rng rng(9);
	auto s=make(rng,false,true);
	s.size=512;
	Learner learner;
	learn(learner,s,rng,60);
	if (!learner.layout()) return;
	const auto &layout=*learner.layout();
	std::vector<unreal::Buffer> many;
	for (int i=0;i<64;++i) {
		s.advance(rng);
		many.push_back(s.buffer(rng));
	}
	using clock=std::chrono::steady_clock;
	double best=1e9,sum=0,look=1e9;
	for (int round=0;round<200;++round) {
		auto work=many;
		auto t=clock::now();
		for (auto &b:work) {
			View v;
			if (!read(layout,b.data(),b.rows.size(),v)) continue;
			auto shown=v;
			shown.now.at[0]+=100;
			write(layout,b.data(),v,shown);
		}
		const double us=microseconds(clock::now()-t)/double(work.size());
		best=std::min(best,us);
		sum+=us;
		t=clock::now();
		unsigned n=0;
		for (auto &b:work) n+=looks_like_view(b.data()+4*(b.rows.size()/8),128);
		look=std::min(look,microseconds(clock::now()-t)/double(work.size())/(n>100000?2:1));
	}
	std::printf("timing: reading, checking and writing one View of %zu fields: best %.2f us, mean %.2f us; turning other constants of 2 KiB away: %.2f us\n",
		layout.slots.size(),best,sum/200,look);
	CHECK(best<20,"slower than 20 us");
}

int main() {
	recognition();
	doubts();
	strangers();
	rewriting();
	frames();
	carried();
	timing();
	std::printf(failures?"%d failures\n":"camera view: all passed\n",failures);
	return failures!=0;
}
