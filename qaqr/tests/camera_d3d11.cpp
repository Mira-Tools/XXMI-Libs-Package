// The camera behind the runtime's Direct3D 11 hooks: a made-up game fills its
// constants on the software adapter, and the graphics memory is read back. No
// window, no game; the keys are this program's own.
//   cl /std:c++20 /EHsc /O2 /MT /I <root of the sources> camera_d3d11.cpp
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <Xinput.h>
static bool keys[256];
static SHORT TestKey(int key) {return keys[key&255]?SHORT(0x8000):SHORT(0);}
static HWND TestWindow() {return HWND(1);}
static DWORD TestOwner(HWND,DWORD *process) {*process=GetCurrentProcessId();return 1;}
#define GetAsyncKeyState TestKey
#define GetForegroundWindow TestWindow
#define GetWindowThreadProcessId TestOwner
#include "../../DirectX11/Mira/CameraView.cpp"
#include "../../DirectX11/Mira/CameraFrames.cpp"
#include "../../DirectX11/Mira/CameraSettings.cpp"
#include "../../DirectX11/Mira/CameraRig.cpp"
#include "../../DirectX11/Mira/Camera.cpp"
#include "../../DirectX11/Mira/Camera11.cpp"
#include "camera_unreal.h"
#include <chrono>
#include <cstdio>
#include <numeric>
#pragma comment(lib,"xinput9_1_0.lib")

FILE *LogFile=stdout;
LogVerbosity gLogVerbosity=LogVerbosity::INFO;
bool gLogDebug=false;
void LogOverlay(LogLevel,const char *,...) {}
void LogOverlayW(LogLevel,const wchar_t *,...) {}

namespace C=Mira::Camera;
namespace H=Mira::Camera11;
using unreal::Rng;
using unreal::uniform;
static int failures;
#define CHECK(x) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: %s\n",__FILE__,__LINE__,#x);}} while (0)

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static ID3D11Buffer *buffer(UINT bytes,bool dynamic,const void *data=nullptr) {
	const D3D11_BUFFER_DESC d{bytes,data?D3D11_USAGE_IMMUTABLE:dynamic?D3D11_USAGE_DYNAMIC:D3D11_USAGE_DEFAULT,
		D3D11_BIND_CONSTANT_BUFFER,dynamic?UINT(D3D11_CPU_ACCESS_WRITE):0u,0,0};
	const D3D11_SUBRESOURCE_DATA s{data,0,0};
	ID3D11Buffer *b{};
	// As HackerDevice::CreateBuffer.
	device->CreateBuffer(&d,H::Create(&d,data?&s:nullptr),&b);
	return b;
}
// As HackerContext::Map and Unmap.
static bool direct;
static void fill(ID3D11Buffer *b,const void *data,size_t bytes) {
	D3D11_MAPPED_SUBRESOURCE m{},real{};
	const HRESULT hr=context->Map(b,0,D3D11_MAP_WRITE_DISCARD,0,&m);
	real=m;
	H::AfterMap(b,0,D3D11_MAP_WRITE_DISCARD,hr,&m);
	direct=m.pData==real.pData;
	std::memcpy(m.pData,data,bytes);
	H::BeforeUnmap(b,0);
	context->Unmap(b,0);
}
static void update(ID3D11Buffer *b,const void *data) {
	context->UpdateSubresource(b,0,nullptr,H::Update(b,0,nullptr,data),0,0);
}
static std::vector<std::array<float,4>> contents(ID3D11Buffer *b,size_t rows) {
	D3D11_BUFFER_DESC d;
	b->GetDesc(&d);
	d.Usage=D3D11_USAGE_STAGING;
	d.BindFlags=0;
	d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
	ID3D11Buffer *copy{};
	device->CreateBuffer(&d,nullptr,&copy);
	context->CopyResource(copy,b);
	D3D11_MAPPED_SUBRESOURCE m{};
	context->Map(copy,0,D3D11_MAP_READ,0,&m);
	std::vector<std::array<float,4>> out(rows);
	std::memcpy(out.data(),m.pData,rows*16);
	context->Unmap(copy,0);
	copy->Release();
	return out;
}
static void settings(const char *text) {
	const auto path=C::folder()/C::settingsFile;
	if (text) {
		std::ofstream(path,std::ios::binary)<<text;
	} else {
		std::error_code ec;
		std::filesystem::remove(path,ec);
	}
}

struct Game {
	Rng rng{42};
	unreal::Camera now,before;
	std::vector<int> order,gaps;
	int frame{};
	double speed=1;
	ID3D11Buffer *pool=buffer(8192,true),*scene=buffer(8192,true),*fixed=buffer(8192,false),*shadow=buffer(256,true),*thing=buffer(512,true);
	unreal::Buffer view;
	unreal::Mat shadowMatrix,shadowWanted;
	Game() {
		now.at[0]=123456;
		now.at[1]=-7890;
		now.at[2]=2345;
		now.nearPlane=1;
		unreal::jitter(now,0,true);
		before=now;
		order.resize(unreal::view(now,before,0,rng).size());
		std::iota(order.begin(),order.end(),0);
		gaps.assign(order.size(),0);
	}
	~Game() {for (auto *b:{pool,scene,fixed,shadow,thing}) b->Release();}
	// How a deferred shadow finds its map, for any camera.
	static unreal::Mat to_shadow(const unreal::Mat &screen,const float *at) {
		unreal::Camera sun;
		sun.yaw=40;
		sun.pitch=-55;
		const unreal::Mat box{{{4e-4f,0,0,0},{0,-4e-4f,0,0},{0,0,2e-5f,0},{.5f,.5f,.5f,1}}};
		return screen*unreal::move(at[0]-123400,at[1]+7800,at[2]-2300)*sun.view()*box;
	}
	unreal::Mat screen(const unreal::Mat &clipToTranslated) const {
		const unreal::Mat s{{{1,0,0,0},{0,1,0,0},{0,0,0,1},{0,0,now.nearPlane,0}}};
		return s*clipToTranslated;
	}
	std::vector<std::array<float,4>> other,otherSeen;
	// One frame: the View twice by Map, once by UpdateSubresource, a shadow, an object, Present.
	void run() {
		before=now;
		++frame;
		now.yaw+=uniform(rng,-1,1)*speed;
		now.pitch=std::clamp(now.pitch+uniform(rng,-1,1)*speed,-60.,30.);
		for (auto &x:now.at) x+=float(uniform(rng,-4,4)*speed);
		unreal::jitter(now,frame,true);
		view=unreal::lay_out(unreal::view(now,before,frame,rng),order,gaps,512,rng);
		fill(pool,view.data(),view.rows.size()*16);
		fill(scene,view.data(),view.rows.size()*16);
		update(fixed,view.data());
		const unreal::Products p(now);
		shadowMatrix=to_shadow(screen(p.ctw),now.at);
		std::array<unreal::Mat,2> s{shadowMatrix,unreal::Mat{{{3,1,4,1},{5,9,2,6},{5,3,5,8},{9,7,9,3}}}};
		fill(shadow,&s,sizeof s);
		other.assign(32,{});
		for (auto &r:other) for (auto &x:r) x=float(uniform(rng,-1000,1000));
		fill(thing,other.data(),other.size()*16);
	}
	void present() {C::Frame(false,2560,1440);}
};
static double difference(const std::vector<std::array<float,4>> &a,const std::vector<std::array<float,4>> &b) {
	double most=0;
	for (size_t i=0;i<a.size();++i) for (int k=0;k<4;++k) if (std::memcmp(&a[i][k],&b[i][k],4)) most=std::max({most,std::abs(double(a[i][k])-b[i][k]),1e-30});
	return most;
}

int main() {
	// Not the runtime that may lie beside this program.
	const auto system=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto create=system?reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(system,"D3D11CreateDevice")):nullptr;
	const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
	if (!create || FAILED(create(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&context))) {
		std::printf("no software adapter\n");
		return 1;
	}
	settings(nullptr);
	{
		Game g;
		// Without a file nothing is intercepted.
		C::Frame(false,2560,1440);
		bool same=true;
		for (int i=0;i<5;++i) {
			g.run();
			same=same && direct && !difference(contents(g.pool,512),g.view.rows);
			g.present();
		}
		CHECK(same && !C::Watching() && C::Takes()==C::Take::Nothing && !C::IsOn());

		settings("[camera]\ntoggle=f7\nmove_speed=3\nturn_with_game=off\n");
		C::Frame(true,2560,1440);
		CHECK(C::Watching() && !C::GetStatus().ready);
		int took=0;
		while (took<200 && !C::GetStatus().ready) {
			g.run();
			CHECK(!difference(contents(g.pool,512),g.view.rows));
			g.present();
			++took;
		}
		CHECK(C::GetStatus().ready && !C::Watching());
		std::printf("understood after %d frames\n",took);
		const auto &layout=*C::module().learner.layout();

		keys[VK_F7]=true;
		g.present();
		keys[VK_F7]=false;
		CHECK(C::GetStatus().on && C::Watching());
		keys[VK_NUMPAD8]=keys[VK_RIGHT]=true;
		double shadowError=0,chain=0;
		C::Eye last{};
		int shown=0,copies=0;
		for (int i=0;i<200;++i) {
			// The camera flies by the clock. On a busy machine it must not turn all the way round.
			Sleep(5);
			if (C::GetStatus().turned>60) keys[VK_NUMPAD8]=keys[VK_RIGHT]=false;
			g.run();
			const auto a=contents(g.pool,512),b=contents(g.scene,512),c=contents(g.fixed,512);
			copies+=!difference(a,b) && !difference(a,c);
			C::View v;
			const bool ok=C::read(layout,reinterpret_cast<const C::Row *>(a.data()),a.size(),v);
			if (i>4) CHECK(ok && difference(a,g.view.rows)>0);
			if (ok && difference(a,g.view.rows)>0) {
				if (shown++) for (int k=0;k<3;++k) chain=std::max(chain,std::abs(v.before.at[k]-last.at[k]));
				last=v.now;
				// The shadow as the game would have worked it out for the shown camera.
				unreal::Camera moved=g.now;
				float at[3]{float(v.now.at[0]),float(v.now.at[1]),float(v.now.at[2])};
				unreal::Mat ctw;
				const auto r=a.data()+layout.row_of(C::Field::ClipToTranslatedWorld);
				std::memcpy(&ctw,r,64);
				const auto want=Game::to_shadow(g.screen(ctw),at);
				const auto got=contents(g.shadow,8);
				for (int x=0;x<4;++x) for (int y=0;y<3;++y) shadowError=std::max(shadowError,std::abs(double(got[size_t(x)][size_t(y)])-want.v[x][y])/std::max(1.,std::abs(double(want.v[x][y]))));
				CHECK(got[4][0]==3 && got[7][3]==3);
			}
			CHECK(!difference(contents(g.thing,32),g.other));
			g.present();
		}
		keys[VK_NUMPAD8]=keys[VK_RIGHT]=false;
		const auto s=C::GetStatus();
		std::printf("flying: %d of 200 frames shown from elsewhere, copies alike in %d, previous camera within %g cm, shadows within %.1e, %.2f m and %.0f degrees away, %.1f us a View\n",
			shown,copies,chain,shadowError,s.away,s.turned,s.cost);
		CHECK(shown>=196 && copies==200 && chain==0 && shadowError<1e-3 && s.away>1 && s.turned>10 && s.beyond && s.carried>=196);
		// A View that is created with its contents.
		g.run();
		auto *born=buffer(UINT(g.view.rows.size()*16),false,g.view.data());
		CHECK(!difference(contents(born,512),contents(g.pool,512)) && difference(contents(born,512),g.view.rows)>0);
		born->Release();
		// Memory that is handed in twice, as Direct3D 12 may do, is written once.
		auto twice=g.view.rows;
		CHECK(C::Patch(twice.data(),twice.size()*16)==C::Kind::View);
		const auto once=twice;
		CHECK(C::Patch(twice.data(),twice.size()*16)==C::Kind::Ours && !difference(once,twice));
		g.present();

		keys[VK_F7]=true;
		g.present();
		keys[VK_F7]=false;
		CHECK(!C::GetStatus().on);
		// One frame still knows where the last one was seen from.
		g.run();
		C::View v;
		const auto a=contents(g.pool,512);
		CHECK(C::read(layout,reinterpret_cast<const C::Row *>(a.data()),a.size(),v) && std::abs(v.now.at[0]-double(g.now.at[0]))<1e-9);
		double away=0;
		for (int k=0;k<3;++k) away=std::max(away,std::abs(v.before.at[k]-double(g.before.at[k])));
		CHECK(away>10);
		g.present();
		for (int i=0;i<20;++i) {
			g.run();
			CHECK(!difference(contents(g.pool,512),g.view.rows) && !difference(contents(g.shadow,4),{{std::bit_cast<std::array<std::array<float,4>,4>>(g.shadowMatrix)[0],
				std::bit_cast<std::array<std::array<float,4>,4>>(g.shadowMatrix)[1],std::bit_cast<std::array<std::array<float,4>,4>>(g.shadowMatrix)[2],
				std::bit_cast<std::array<std::array<float,4>,4>>(g.shadowMatrix)[3]}}));
			g.present();
			if (i>2) CHECK(!C::Watching() && direct);
		}

		// A tool operates it, with a file that binds no switch. Words that make
		// no sense now are turned down.
		settings("[camera]\npath=on\n");
		C::Frame(true,2560,1440);
		CHECK(C::GetStatus().enabled && !C::Watching());
		CHECK(C::Act(C::Action::PathAdd)==C::Answer::NotOn && C::Act(C::Action::Hold)==C::Answer::NotOn);
		auto frames=[&](int n) {
			for (int i=0;i<n;++i) {
				g.run();
				g.present();
			}
		};
		CHECK(C::Act(C::Action::On)==C::Answer::Done);
		frames(5);
		CHECK(C::GetStatus().on && C::Act(C::Action::On)==C::Answer::Done);
		frames(2);
		CHECK(C::GetStatus().on && C::Act(C::Action::PathAdd)==C::Answer::Done);
		frames(2);
		CHECK(C::GetStatus().keyframes==1 && C::Act(C::Action::Hold)==C::Answer::Done);
		frames(2);
		CHECK(C::GetStatus().held && C::Act(C::Action::Reset)==C::Answer::NotOn && C::Act(C::Action::Resume)==C::Answer::Done);
		frames(2);
		CHECK(!C::GetStatus().held && C::SetLens(40,0)==C::Answer::Done && C::Act(C::Action::Off)==C::Answer::Done);
		frames(3);
		CHECK(!C::GetStatus().on && std::abs(C::GetStatus().fov-40)<1e-3);
		CHECK(C::SetLens(0,0)==C::Answer::Done);
		frames(6);
		CHECK(!C::Watching());

		// The lens alone.
		settings("[camera]\nfov=30\n");
		C::Frame(true,2560,1440);
		for (int i=0;i<10;++i) {
			g.run();
			if (i>4) {
				const auto l=contents(g.pool,512);
				CHECK(C::read(layout,reinterpret_cast<const C::Row *>(l.data()),l.size(),v));
				CHECK(std::abs(2*std::atan(1/v.now.lens.y)*180/3.14159265-30)<1e-3 && v.now.at[0]==double(g.now.at[0]));
				CHECK(std::abs(v.now.lens.y/v.now.lens.x-2560./1440)<1e-5);
			}
			g.present();
		}
		// Another module's camera, without any file.
		settings(nullptr);
		C::Frame(true,2560,1440);
		CHECK(C::Act(C::Action::On)==C::Answer::Disabled && C::SetLens(50,0)==C::Answer::Disabled && !C::GetStatus().enabled);
		struct Play final : C::Source {
			int calls{};
			bool Sample(const C::WorldPose &game,C::WorldPose &out) override {
				++calls;
				out=game;
				out.position=out.position+C::Vec3{1,2,3};
				out.fov=40;
				return calls<20;
			}
		} play;
		C::SetSource(&play);
		int seen=0;
		for (int i=0;i<40;++i) {
			g.run();
			const auto l=contents(g.pool,512);
			if (C::read(layout,reinterpret_cast<const C::Row *>(l.data()),l.size(),v)) seen+=std::abs(v.now.at[0]-double(g.now.at[0])-300)<.1;
			g.present();
		}
		C::SetSource(nullptr);
		std::printf("another module's camera: asked %d times, shown %d frames\n",play.calls,seen);
		CHECK(seen==19);
		g.present();
		g.run();
		g.present();
		g.run();
		CHECK(!C::Watching());

		// What a frame of a game costs: 3 Views and 3000 small constants.
		auto time=[&](const char *what) {
			std::vector<std::array<float,4>> little(16);
			for (auto &r:little) for (auto &x:r) x=float(uniform(g.rng,-10,10));
			double best=1e9;
			for (int round=0;round<20;++round) {
				g.run();
				const auto t=std::chrono::steady_clock::now();
				for (int i=0;i<3000;++i) fill(g.shadow,little.data(),256);
				best=std::min(best,std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t).count());
				g.present();
			}
			double view=1e9;
			for (int round=0;round<200;++round) {
				const auto t=std::chrono::steady_clock::now();
				for (int i=0;i<10;++i) fill(g.pool,g.view.data(),g.view.rows.size()*16);
				view=std::min(view,std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t).count()/10);
			}
			std::printf("%s: 3000 small constants %.0f us, one View of 8 KiB through Map and Unmap %.2f us\n",what,best,view);
			return best;
		};
		const double off=time("while the camera is off");
		settings("[camera]\ntoggle=f7\n");
		C::Frame(true,2560,1440);
		keys[VK_F7]=true;
		g.present();
		keys[VK_F7]=false;
		keys[VK_NUMPAD8]=true;
		for (int i=0;i<10;++i) {
			g.run();
			g.present();
		}
		const double on=time("while it flies");
		CHECK(on-off<3000);
	}
	settings(nullptr);
	context->Release();
	device->Release();
	std::printf(failures?"%d failures\n":"camera on Direct3D 11: all passed\n",failures);
	return failures!=0;
}
