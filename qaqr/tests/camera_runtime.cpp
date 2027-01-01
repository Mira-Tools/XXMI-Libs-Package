// The camera inside the built runtime: loads d3d11.dll, given as the argument
// or found two folders up, renders on the software adapter in a hidden window
// on a desktop of its own, and reads back the constants the graphics card got.
//
// The runtime leaves software devices alone. So this program, not the runtime,
// gives the adapter another vendor, and it answers for the keyboard itself.
// What the game gets to hear are messages it posts to its own window.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include "../../DirectX11/Mira/CameraView.cpp"
#include "camera_unreal.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <string>
#include <utility>
#include <vector>
#pragma comment(lib,"dxgi.lib")
#pragma comment(lib,"user32.lib")

namespace fs=std::filesystem;
namespace C=Mira::Camera;
using unreal::Rng;
using unreal::uniform;
static int failures;
#define CHECK(x) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: %s\n",__FILE__,__LINE__,#x);}} while (0)
#define REQUIRE(x) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: %s (error %lu)\n",__FILE__,__LINE__,#x,GetLastError());return;}} while (0)

static bool keys[256];
static SHORT WINAPI TestKey(int key) {return keys[key&255]?SHORT(0x8000):SHORT(0);}
static bool focused=true;
static HWND WINAPI TestWindow() {return GetDesktopWindow();}
static DWORD WINAPI TestOwner(HWND,DWORD *process) {
	if (process) *process=GetCurrentProcessId()+(focused?0:4);
	return GetCurrentThreadId();
}
// What reached the window of the game: keys as they are, buttons by their message.
static std::vector<std::pair<UINT,WPARAM>> heard;
static LRESULT CALLBACK TestProc(HWND window,UINT message,WPARAM w,LPARAM l) {
	if ((message>=WM_KEYFIRST && message<=WM_KEYLAST) || (message>=WM_MOUSEFIRST && message<=WM_MOUSELAST)) {
		heard.emplace_back(message,w);
		return 0;
	}
	return DefWindowProcW(window,message,w,l);
}
// The first bytes of every function that the runtime may take the input with.
static std::string functions() {
	std::string out;
	const auto add=[&](HMODULE module,LPCSTR name) {
		if (const auto *code=module?reinterpret_cast<const char *>(GetProcAddress(module,name)):nullptr) out.append(code,16);
	};
	for (const char *name:{"PeekMessageA","PeekMessageW","GetMessageA","GetMessageW","GetAsyncKeyState","GetKeyState","GetKeyboardState","GetRawInputBuffer"})
		add(GetModuleHandleW(L"user32.dll"),name);
	for (const wchar_t *library:{L"xinput1_4.dll",L"xinput9_1_0.dll"}) add(GetModuleHandleW(library),"XInputGetState");
	return out;
}
using GetDesc=HRESULT(STDMETHODCALLTYPE *)(IDXGIAdapter *,DXGI_ADAPTER_DESC *);
static GetDesc realDesc;
static HRESULT STDMETHODCALLTYPE vendor(IDXGIAdapter *adapter,DXGI_ADAPTER_DESC *desc) {
	const HRESULT hr=realDesc(adapter,desc);
	if (SUCCEEDED(hr) && desc->VendorId==0x1414) desc->VendorId=0x10de;
	return hr;
}
static void *replace(void **slot,void *with) {
	DWORD old{};
	VirtualProtect(slot,sizeof *slot,PAGE_READWRITE,&old);
	return std::exchange(*slot,with);
}
static bool replace_import(HMODULE module,const char *name,void *with) {
	auto *base=reinterpret_cast<BYTE *>(module);
	const auto &nt=*reinterpret_cast<IMAGE_NT_HEADERS *>(base+reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	auto *entry=reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base+nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (;entry->Name;++entry) {
		auto *names=reinterpret_cast<IMAGE_THUNK_DATA *>(base+entry->OriginalFirstThunk),*slots=reinterpret_cast<IMAGE_THUNK_DATA *>(base+entry->FirstThunk);
		for (;names->u1.AddressOfData;++names,++slots)
			if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
				!std::strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base+names->u1.AddressOfData)->Name,name)) {
				replace(reinterpret_cast<void **>(&slots->u1.Function),with);
				return true;
			}
	}
	return false;
}

static void render(const fs::path &root) {
	IDXGIFactory4 *factory{};
	IDXGIAdapter *adapter{};
	REQUIRE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
	realDesc=reinterpret_cast<GetDesc>(replace(*reinterpret_cast<void ***>(adapter)+8,reinterpret_cast<void *>(vendor)));
	// The system's, by its full place: the runtime just built may lie beside this program.
	const auto system=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto create=system?reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(system,"D3D11CreateDeviceAndSwapChain")):nullptr;
	REQUIRE(create);
	const HMODULE runtime=LoadLibraryW((root/"d3d11.dll").c_str());
	REQUIRE(runtime && replace_import(runtime,"GetAsyncKeyState",reinterpret_cast<void *>(TestKey)) &&
		replace_import(runtime,"GetForegroundWindow",reinterpret_cast<void *>(TestWindow)) &&
		replace_import(runtime,"GetWindowThreadProcessId",reinterpret_cast<void *>(TestOwner)));
	WNDCLASSW type{};
	type.lpfnWndProc=TestProc;
	type.hInstance=GetModuleHandleW(nullptr);
	type.lpszClassName=L"MiraCameraTest";
	RegisterClassW(&type);
	const HWND window=CreateWindowW(type.lpszClassName,L"",WS_POPUP,0,0,160,90,nullptr,nullptr,type.hInstance,nullptr);
	REQUIRE(window);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc={160,90,{60,1},DXGI_FORMAT_R8G8B8A8_UNORM};
	desc.SampleDesc.Count=1;
	desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount=1;
	desc.OutputWindow=window;
	desc.Windowed=TRUE;
	IDXGISwapChain *swap{};
	ID3D11Device *device{};
	ID3D11DeviceContext *context{};
	REQUIRE(SUCCEEDED(create(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&desc,&swap,&device,nullptr,&context)));

	const D3D11_BUFFER_DESC mapped{8192,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0},
		plain{8192,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0},back{8192,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
	ID3D11Buffer *pool{},*fixed{},*copy{};
	REQUIRE(SUCCEEDED(device->CreateBuffer(&mapped,nullptr,&pool)) && SUCCEEDED(device->CreateBuffer(&plain,nullptr,&fixed)) &&
		SUCCEEDED(device->CreateBuffer(&back,nullptr,&copy)));
	auto contents=[&](ID3D11Buffer *b,UINT bytes) {
		std::vector<std::array<float,4>> out(512);
		const D3D11_BOX box{0,0,0,bytes,1,1};
		context->CopySubresourceRegion(copy,0,0,0,0,b,0,&box);
		D3D11_MAPPED_SUBRESOURCE m{};
		if (SUCCEEDED(context->Map(copy,0,D3D11_MAP_READ,0,&m))) {
			std::memcpy(out.data(),m.pData,bytes);
			context->Unmap(copy,0);
		}
		return out;
	};

	Rng rng(8);
	unreal::Camera now,before;
	now.at[0]=50000;
	now.at[1]=-8000;
	now.at[2]=900;
	const auto fields=unreal::view(now,now,0,rng).size();
	std::vector<int> order(fields),gaps(fields);
	std::iota(order.begin(),order.end(),0);
	C::Learner learner;
	int frame=0;
	struct Seen {bool alike,own;C::View view;};
	auto step=[&] {
		for (MSG message;PeekMessageW(&message,nullptr,0,0,PM_REMOVE);) DispatchMessageW(&message);
		before=now;
		now.yaw+=uniform(rng,-1,1);
		now.pitch=std::clamp(now.pitch+uniform(rng,-1,1),-40.,20.);
		for (auto &x:now.at) x+=float(uniform(rng,-4,4));
		unreal::jitter(now,++frame,true);
		const auto b=unreal::lay_out(unreal::view(now,before,frame,rng),order,gaps,512,rng);
		if (!learner.layout()) {
			learner.offer(b.data(),512);
			learner.commit();
		}
		D3D11_MAPPED_SUBRESOURCE m{};
		if (SUCCEEDED(context->Map(pool,0,D3D11_MAP_WRITE_DISCARD,0,&m))) {
			std::memcpy(m.pData,b.data(),8192);
			context->Unmap(pool,0);
		}
		context->UpdateSubresource(fixed,0,nullptr,b.data(),0,0);
		const D3D11_BUFFER_DESC once{8192,D3D11_USAGE_IMMUTABLE,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
		const D3D11_SUBRESOURCE_DATA data{b.data(),0,0};
		ID3D11Buffer *born{};
		device->CreateBuffer(&once,&data,&born);
		const auto x=contents(pool,8192),y=contents(fixed,8192),z=contents(born,8192);
		born->Release();
		Seen s{!std::memcmp(x.data(),y.data(),8192) && !std::memcmp(x.data(),z.data(),8192),!std::memcmp(x.data(),b.data(),8192),{}};
		if (learner.layout()) C::read(*learner.layout(),reinterpret_cast<const C::Row *>(x.data()),512,s.view);
		swap->Present(0,0);
		return s;
	};
	auto tap=[&](int key) {
		keys[key]=true;
		step();
		keys[key]=false;
		step();
	};

	bool own=true,alike=true;
	for (int i=0;i<40;++i) {
		const auto s=step();
		own&=s.own;
		alike&=s.alike;
	}
	CHECK(own && alike);

	LoadLibraryW(L"xinput1_4.dll");
	const auto untouched=functions();
	SetFocus(window);
	const auto post=[&](UINT message,WPARAM w=0,LPARAM l=0) {PostMessageW(window,message,w,l);};
	const auto again=LPARAM(1u<<30|1),up=LPARAM(3u<<30|1);
	const auto said=[&](UINT message,WPARAM w) {return std::count(heard.begin(),heard.end(),std::pair{message,w});};
	// Walks, and goes on holding the key as the camera starts.
	keys['W']=true;
	post(WM_KEYDOWN,'W',1);
	step();
	CHECK(said(WM_KEYDOWN,'W')==1 && functions()==untouched);
	heard.clear();
	tap(VK_F7);
	const bool taken=functions()!=untouched;
	step();
	CHECK(taken && said(WM_KEYUP,'W')==1);
	heard.clear();
	post(WM_KEYDOWN,'W',again);
	post(WM_KEYDOWN,'E',1);
	post(WM_KEYUP,'E',up);
	post(WM_CHAR,'e',1);
	post(WM_LBUTTONDOWN,MK_LBUTTON);
	post(WM_LBUTTONUP);
	post(WM_MOUSEMOVE,0,MAKELPARAM(20,20));
	const auto wide=step();
	// A lock that is switched on is no key that is held.
	BYTE table[256]{},told[256]{};
	table[VK_CAPITAL]=1;
	SetKeyboardState(table);
	CHECK(heard.empty() && GetKeyState(VK_CAPITAL)==1 && GetKeyboardState(told) && told[VK_CAPITAL]==1 && !GetAsyncKeyState('W'));
	post(WM_MOUSEWHEEL,MAKEWPARAM(0,3*WHEEL_DELTA));
	step();
	const auto nearer=step();
	CHECK(heard.empty() && nearer.view.now.lens.y>1.2*wide.view.now.lens.y);
	post(WM_MOUSEWHEEL,MAKEWPARAM(0,WORD(-3*WHEEL_DELTA)));
	// The camera rests: the game has its keys, but not the one it was never told about.
	tap(VK_F8);
	post(WM_KEYDOWN,'W',again);
	post(WM_KEYDOWN,'D',1);
	step();
	CHECK(said(WM_KEYDOWN,'D')==1 && said(WM_KEYDOWN,'W')==0);
	heard.clear();
	// It flies on, and another program comes to the front.
	tap(VK_F8);
	step();
	CHECK(said(WM_KEYUP,'D')==0);
	heard.clear();
	focused=false;
	step();
	post(WM_KEYDOWN,'Q',1);
	step();
	CHECK(said(WM_KEYDOWN,'Q')==1);
	focused=true;
	step();
	heard.clear();
	post(WM_KEYDOWN,'Q',1);
	step();
	CHECK(heard.empty());
	// Everybody stands still, until the one who is played has to move again.
	tap('P');
	step();
	// Off, with the key still held, and then not.
	tap(VK_F7);
	post(WM_KEYDOWN,'W',again);
	step();
	CHECK(said(WM_KEYDOWN,'W')==0);
	keys['W']=false;
	post(WM_KEYUP,'W',up);
	for (int i=0;i<3;++i) step();
	CHECK(functions()==untouched);
	heard.clear();
	post(WM_KEYDOWN,'W',1);
	step();
	CHECK(said(WM_KEYDOWN,'W')==1);
	std::printf("in the runtime: the input is taken and given back, no function of the system is left changed\n");

	tap(VK_F7);
	keys[VK_NUMPAD8]=true;
	int shown=0;
	double chain=0;
	C::Eye last{};
	for (int i=0;i<50;++i) {
		Sleep(10);
		const auto s=step();
		alike&=s.alike;
		if (s.own) continue;
		if (shown++) for (int k=0;k<3;++k) chain=std::max(chain,std::abs(s.view.before.at[k]-last.at[k]));
		last=s.view.now;
	}
	keys[VK_NUMPAD8]=false;
	double away=0;
	for (int k=0;k<3;++k) away+=std::pow((last.at[k]-double(now.at[k]))/100,2);
	std::printf("in the runtime: %d of 50 frames shown from elsewhere, %.2f m away, previous camera within %g cm\n",shown,std::sqrt(away),chain);
	CHECK(alike && shown>=49 && away>.25 && chain==0);
	tap(VK_F7);
	step();
	own=true;
	for (int i=0;i<15;++i) own&=step().own;
	CHECK(own);
	CHECK(functions()==untouched);
	// Only when it is asked for.
	std::ofstream(root/"mira-camera.ini",std::ios::binary)<<"[camera]\ntoggle=f7\ntake_input=off\n";
	tap(VK_F10);
	for (int i=0;i<5;++i) step();
	tap(VK_F7);
	heard.clear();
	post(WM_KEYDOWN,'W',1);
	CHECK(!step().own && said(WM_KEYDOWN,'W')==1 && functions()==untouched);
	tap(VK_F7);
	// F10 reads the settings again.
	std::ofstream(root/"mira-camera.ini",std::ios::binary)<<"[camera]\nfov=25\n";
	tap(VK_F10);
	for (int i=0;i<5;++i) step();
	const auto s=step();
	CHECK(!s.own && std::abs(2*std::atan(1/s.view.now.lens.y)*180/3.14159265358979-25)<1e-3);
	fs::remove(root/"mira-camera.ini");
	tap(VK_F10);
	for (int i=0;i<5;++i) step();
	CHECK(step().own);
}

int wmain(int count,wchar_t **args) {
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr,exe,MAX_PATH);
	const auto dll=count>1?fs::path(args[1]):fs::path(exe).parent_path().parent_path().parent_path()/"d3d11.dll";
	const auto root=fs::path(exe).parent_path()/"camera-runtime-case";
	std::error_code error;
	fs::remove_all(root,error);
	fs::create_directories(root/"Mods");
	if (!fs::copy_file(dll,root/"d3d11.dll",error)) {
		std::printf("no runtime at %ls\n",dll.c_str());
		return 1;
	}
	std::ofstream(root/"d3dx.ini",std::ios::binary)<<"[Loader]\ntarget = "<<fs::path(exe).filename().string()<<
		"\n[Logging]\nlog_level = info\nshow_warnings = 0\n[System]\ncheck_foreground_window = 0\nconfig_initialization_delay = 0\n"
		"[Hunting]\nhunting = 2\nreload_config = no_modifiers VK_F10\n";
	std::ofstream(root/"mira-camera.ini",std::ios::binary)<<"[camera]\ntoggle=f7\nhold=f8\nfreeze_pose=p\nturn_with_game=off\n";
	const HDESK desktop=CreateDesktopW(L"MiraCameraTest",nullptr,nullptr,0,GENERIC_ALL,nullptr);
	if (!desktop || !SetThreadDesktop(desktop)) {
		std::printf("no desktop, error %lu\n",GetLastError());
		return 1;
	}
	render(root);
	std::ifstream in(root/"d3d11_log.txt",std::ios::binary);
	const std::string log{std::istreambuf_iterator<char>(in),{}};
	CHECK(log.find("Camera: View constants understood")!=log.npos && log.find("Camera: off, by its switch")!=log.npos);
	const auto stood=log.find("Stage: everybody on screen stands still"),went=log.find("Stage: everybody goes on");
	CHECK(stood!=log.npos && went!=log.npos && stood<went);
	for (size_t at=0;(at=log.find("Camera: ",at))!=log.npos;at+=8) std::printf("  %.110s\n",log.substr(at,log.find('\n',at)-at).c_str());
	std::printf(failures?"%d failures\n":"camera in the runtime: all passed\n",failures);
	std::fflush(stdout);
	// The runtime does not unload its hooks for this.
	TerminateProcess(GetCurrentProcess(),failures?1:0);
	return 0;
}
