#include "CameraInput11.h"

#include "Camera.h"
#include "CameraInput.h"
#include "log.h"
#include "../ReShadeRuntime.hpp"

#include <intrin.h>
#include <array>
#include <iterator>
#include <utility>

namespace Mira::Camera11 {
namespace {
using Camera::Gate;
using Camera::Take;

// Every hook asks who calls. Only the game is kept from its input: the runtime itself, overlays, and whatever else
// watches the keys in this process see what the system says.
struct Range {
	uintptr_t first{},last{};
	bool has(const void *p) const {return uintptr_t(p)>=first && uintptr_t(p)<last;}
	static Range of(HMODULE module) {
		const auto base=uintptr_t(module);
		if (!base) return {};
		const auto *dos=reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
		return {base,base+reinterpret_cast<const IMAGE_NT_HEADERS *>(base+dos->e_lfanew)->OptionalHeader.SizeOfImage};
	}
};
bool game(const void *caller) {
	static const auto program=Range::of(GetModuleHandleW(nullptr));
	if (program.has(caller)) return true;
	// A program that hides what it calls goes through code of its own making, which is in no module.
	HMODULE module{};
	return !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		static_cast<LPCWSTR>(caller),&module);
}

bool raw_input(LPARAM input,RAWINPUT &out) {
	UINT bytes=sizeof out;
	return GetRawInputData(reinterpret_cast<HRAWINPUT>(input),RID_INPUT,&out,&bytes,sizeof out.header)!=UINT(-1);
}
Gate &gate() {
	// Lives as long as the process: a thread of the game may still be in a hook.
	static auto &g=*new Gate({[](int key) {return GetAsyncKeyState(key)<0;},raw_input,Camera::AddMouse});
	return g;
}

decltype(&::PeekMessageA) realPeekA;
decltype(&::PeekMessageW) realPeekW;
decltype(&::GetMessageA) realGetA;
decltype(&::GetMessageW) realGetW;
decltype(&::GetAsyncKeyState) realAsync;
decltype(&::GetKeyState) realState;
decltype(&::GetKeyboardState) realKeyboard;
decltype(&::GetRawInputBuffer) realBuffer;

// What the game is owed comes before its next message, in the thread that has the keyboard.
bool owed(MSG *m,HWND window,UINT first,UINT last,bool remove) {
	if (!gate().owes() || ((first || last) && (first>WM_KEYFIRST || last<WM_MOUSELAST))) return false;
	const HWND focus=GetFocus();
	return focus && (!window || window==focus || IsChild(window,focus)) && gate().release(*m,focus,remove);
}
void filter(MSG *m) {
	if (!gate().keep(*m)) return;
	// The system keeps the data of raw input until this.
	if (m->message==WM_INPUT && GET_RAWINPUT_CODE_WPARAM(m->wParam)==RIM_INPUT) DefWindowProcW(m->hwnd,m->message,m->wParam,m->lParam);
	m->message=WM_NULL;
	m->wParam=0;
	m->lParam=0;
}
template<class Fn> BOOL peek(Fn real,const void *caller,MSG *m,HWND window,UINT first,UINT last,UINT how) {
	if (!m || !game(caller)) return real(m,window,first,last,how);
	if (owed(m,window,first,last,(how&PM_REMOVE)!=0)) return TRUE;
	if (!real(m,window,first,last,how)) return FALSE;
	if (how&PM_REMOVE) filter(m);
	return TRUE;
}
template<class Fn> BOOL get(Fn real,const void *caller,MSG *m,HWND window,UINT first,UINT last) {
	if (!m || !game(caller)) return real(m,window,first,last);
	if (owed(m,window,first,last,true)) return TRUE;
	const BOOL got=real(m,window,first,last);
	if (got>0) filter(m);
	return got;
}
BOOL WINAPI PeekA(MSG *m,HWND w,UINT a,UINT b,UINT how) {return peek(realPeekA,_ReturnAddress(),m,w,a,b,how);}
BOOL WINAPI PeekW(MSG *m,HWND w,UINT a,UINT b,UINT how) {return peek(realPeekW,_ReturnAddress(),m,w,a,b,how);}
BOOL WINAPI GetA(MSG *m,HWND w,UINT a,UINT b) {return get(realGetA,_ReturnAddress(),m,w,a,b);}
BOOL WINAPI GetW(MSG *m,HWND w,UINT a,UINT b) {return get(realGetW,_ReturnAddress(),m,w,a,b);}

SHORT WINAPI Async(int key) {
	const SHORT is=realAsync(key);
	return is && game(_ReturnAddress()) && gate().hidden(key)?0:is;
}
SHORT WINAPI State(int key) {
	const SHORT is=realState(key);
	// Without the high bits, which say that it is held, the lowest one tells a lock that is switched on.
	return is<0 && game(_ReturnAddress()) && gate().hidden(key)?SHORT(is&1):is;
}
BOOL WINAPI Keyboard(BYTE *states) {
	const BOOL got=realKeyboard(states);
	if (got && states && game(_ReturnAddress())) gate().keyboard(*reinterpret_cast<BYTE (*)[256]>(states));
	return got;
}
UINT WINAPI Buffer(RAWINPUT *data,UINT *size,UINT header) {
	const UINT got=realBuffer(data,size,header);
	if (got && got!=UINT(-1) && data && game(_ReturnAddress())) gate().buffer(data,got);
	return got;
}

// The game brings the XInput it was made for, and an overlay may bring another. Ordinal 100 is the state with the
// guide button.
constexpr const wchar_t *libraries[]={L"xinput1_4.dll",L"xinput1_3.dll",L"xinput9_1_0.dll",L"xinput1_2.dll",L"xinput1_1.dll"};
constexpr size_t padCount=2*std::size(libraries);
using GetPad=DWORD(WINAPI *)(DWORD,XINPUT_STATE *);
GetPad realPad[padCount];
template<size_t N> DWORD WINAPI PadState(DWORD index,XINPUT_STATE *state) {
	const DWORD got=realPad[N](index,state);
	if (got==ERROR_SUCCESS && state && game(_ReturnAddress())) gate().pad(index,*state);
	return got;
}
template<size_t... N> constexpr std::array<GetPad,sizeof...(N)> pad_states(std::index_sequence<N...>) {return {PadState<N>...};}
constexpr auto padStates=pad_states(std::make_index_sequence<padCount>{});

struct Hook {
	const char *name;
	void *with;
	void **real;
	void *target{};
	bool made{};
};
Hook hooks[]={
	{"PeekMessageA",PeekA,reinterpret_cast<void **>(&realPeekA)},{"PeekMessageW",PeekW,reinterpret_cast<void **>(&realPeekW)},
	{"GetMessageA",GetA,reinterpret_cast<void **>(&realGetA)},{"GetMessageW",GetW,reinterpret_cast<void **>(&realGetW)},
	{"GetAsyncKeyState",Async,reinterpret_cast<void **>(&realAsync)},{"GetKeyState",State,reinterpret_cast<void **>(&realState)},
	{"GetKeyboardState",Keyboard,reinterpret_cast<void **>(&realKeyboard)},{"GetRawInputBuffer",Buffer,reinterpret_cast<void **>(&realBuffer)}};
Hook padHooks[padCount];

// Made once and then only switched, so that the way to the system's function stays where it is for whoever is on it.
bool queue(Hook &h,void *target) {
	if (h.made && h.target==target) {
		reshade::hook{target,*h.real,h.with}.enable();
		return true;
	}
	if (h.made || !target || !QueueHook(h.name,target,h.with)) return false;
	h.target=target;
	*h.real=reshade::hooks::call(h.with,target);
	return h.made=*h.real!=nullptr;
}
bool hook() {
	const HMODULE user=GetModuleHandleW(L"user32.dll");
	bool all=user!=nullptr;
	for (auto &h:hooks) all=all && queue(h,reinterpret_cast<void *>(GetProcAddress(user,h.name)));
	// Without a gamepad the camera still flies.
	for (size_t i=0;i<std::size(libraries);++i) if (const HMODULE library=GetModuleHandleW(libraries[i])) {
		const LPCSTR names[]={"XInputGetState",MAKEINTRESOURCEA(100)};
		for (size_t n=0;n<2;++n) if (void *const target=reinterpret_cast<void *>(GetProcAddress(library,names[n]))) {
			auto &h=padHooks[2*i+n];
			bool taken=false;
			for (const auto &other:padHooks) taken=taken || (&other!=&h && other.made && other.target==target);
			if (taken) continue;
			h.name="XInputGetState";
			h.with=reinterpret_cast<void *>(padStates[2*i+n]);
			h.real=reinterpret_cast<void **>(&realPad[2*i+n]);
			queue(h,target);
		}
	}
	// All or none: half of them would leave keys stuck.
	if (!all) return false;
	return InstallQueuedHooks();
}
bool unhook() {
	const auto off=[](const Hook &h) {if (h.made) reshade::hook{h.target,*h.real,h.with}.disable();};
	for (const auto &h:hooks) off(h);
	for (const auto &h:padHooks) off(h);
	return InstallQueuedHooks();
}
}

void Input() {
	static enum {Out,In,Failed} state=Out;
	static Take last=Take::Nothing;
	const auto want=Camera::Takes();
	if (want==Take::Nothing && state==Out) return;
	if (state==Failed) {
		// Not again before the camera was off.
		if (!Camera::IsOn()) state=Out;
		return;
	}
	if (state==Out) {
		LARGE_INTEGER began,ready,second;
		QueryPerformanceFrequency(&second);
		QueryPerformanceCounter(&began);
		if (!hook()) {
			unhook();
			state=Failed;
			LogInfo("Camera: the input stays with the game as well, the functions it is read with cannot be hooked\n");
			return;
		}
		state=In;
		QueryPerformanceCounter(&ready);
		LogInfo("Camera: the input is kept from the game, prepared in %.1f ms\n",double(ready.QuadPart-began.QuadPart)*1000/double(second.QuadPart));
	}
	gate().take(want);
	if (last!=want && want==Take::Nothing) {
		const auto t=gate().totals();
		LogInfo("Camera: the game has the input again; %u messages, %u answers about keys and %u about gamepads were kept from it, %u ways of the mouse went to the camera, %u keys were let go of for it\n",
			t.messages,t.questions,t.pads,t.moves,t.released);
	}
	last=want;
	if (want==Take::Nothing && !Camera::IsOn() && gate().done()) {
		unhook();
		state=Out;
	}
}
}
