// What the game gets to know of its input while the camera flies: messages,
// raw input, asked for keys and gamepads, without a hook and without a key
// that is really pressed.
//   cl /std:c++20 /EHsc /O2 /MT camera_input.cpp
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../DirectX11/Mira/CameraInput.cpp"
#include <cstdio>
#include <initializer_list>
#include <map>
#include <vector>
#pragma comment(lib,"user32.lib")

using Mira::Camera::Gate;
using Mira::Camera::Take;
static int failures;
#define CHECK(x) do {if (!(x)) {++failures;std::printf("FAILED %s:%d: %s\n",__FILE__,__LINE__,#x);}} while (0)

static bool held[256];
static std::map<LPARAM,RAWINPUT> inputs;
static float moved[3];
static const Gate::System made_up{
	[](int key) {return held[key&255];},
	[](LPARAM id,RAWINPUT &out) {
		const auto it=inputs.find(id);
		if (it!=inputs.end()) out=it->second;
		return it!=inputs.end();
	},
	[](float right,float down,float wheel) {moved[0]+=right;moved[1]+=down;moved[2]+=wheel;}
};
static MSG message(UINT what,WPARAM w=0,LPARAM l=0,DWORD before=0) {
	MSG m{HWND(1),what,w,l,GetTickCount()-before};
	return m;
}
static LPARAM key_bits(int key,bool up=false,bool again=false) {
	const UINT scan=MapVirtualKeyW(UINT(key),MAPVK_VK_TO_VSC_EX);
	return LPARAM(1u|(scan&0xff)<<16|(scan&0xff00?1u<<24:0u)|(up || again?1u<<30:0u)|(up?1u<<31:0u));
}
static RAWINPUT raw_key(USHORT key,bool up) {
	RAWINPUT r{};
	r.header.dwType=RIM_TYPEKEYBOARD;
	r.header.dwSize=sizeof r;
	r.data.keyboard.VKey=key;
	r.data.keyboard.MakeCode=USHORT(MapVirtualKeyW(key,MAPVK_VK_TO_VSC));
	r.data.keyboard.Flags=up?RI_KEY_BREAK:RI_KEY_MAKE;
	return r;
}
static RAWINPUT raw_mouse(LONG x,LONG y,USHORT flags=0) {
	RAWINPUT r{};
	r.header.dwType=RIM_TYPEMOUSE;
	r.header.dwSize=sizeof r;
	r.data.mouse.lLastX=x;
	r.data.mouse.lLastY=y;
	r.data.mouse.usButtonFlags=flags;
	return r;
}

// A game that keeps what it is told, as Unreal does.
struct Game {
	Gate gate{made_up};
	bool down[256]{};
	bool rawDown[256]{};
	int presses{},repeats{},characters{},looks{};
	LPARAM id{};
	void hear(const MSG &m) {
		const int key=int(m.wParam&255);
		switch (m.message) {
		case WM_KEYDOWN: case WM_SYSKEYDOWN:
			(m.lParam>>30&1?repeats:presses)++;
			down[key]=true;
			break;
		case WM_KEYUP: case WM_SYSKEYUP: down[key]=false;break;
		case WM_LBUTTONDOWN: down[VK_LBUTTON]=true;break;
		case WM_LBUTTONUP: down[VK_LBUTTON]=false;break;
		case WM_XBUTTONDOWN: down[HIWORD(m.wParam)==XBUTTON2?VK_XBUTTON2:VK_XBUTTON1]=true;break;
		case WM_XBUTTONUP: down[HIWORD(m.wParam)==XBUTTON2?VK_XBUTTON2:VK_XBUTTON1]=false;break;
		case WM_MOUSEMOVE: case WM_MOUSEWHEEL: ++looks;break;
		case WM_CHAR: ++characters;break;
		case WM_INPUT: hear(inputs[m.lParam]);break;
		}
	}
	void hear(const RAWINPUT &r) {
		if (r.header.dwType==RIM_TYPEKEYBOARD) {
			if (r.data.keyboard.VKey) rawDown[r.data.keyboard.VKey&255]=!(r.data.keyboard.Flags&RI_KEY_BREAK);
			return;
		}
		if (r.data.mouse.lLastX || r.data.mouse.lLastY) ++looks;
		if (r.data.mouse.usButtonFlags&RI_MOUSE_LEFT_BUTTON_DOWN) rawDown[VK_LBUTTON]=true;
		if (r.data.mouse.usButtonFlags&RI_MOUSE_LEFT_BUTTON_UP) rawDown[VK_LBUTTON]=false;
	}
	// As the hook of PeekMessage does it.
	void send(const MSG &m) {
		for (MSG up;gate.owes() && gate.release(up,nullptr,true);) hear(up);
		if (!gate.keep(m)) hear(m);
	}
	void pump() {send(message(WM_NULL));}
	void press(int key,bool again=false) {
		held[key]=true;
		send(message(WM_KEYDOWN,WPARAM(Mira::Camera::unsided(key)),key_bits(key,false,again)));
	}
	void let_go(int key) {
		held[key]=false;
		send(message(WM_KEYUP,WPARAM(Mira::Camera::unsided(key)),key_bits(key,true)));
	}
	void raw(const RAWINPUT &r) {
		inputs[++id]=r;
		send(message(WM_INPUT,RIM_INPUT,id));
	}
	bool nothing_down() const {
		for (int k=0;k<256;++k) if (down[k] || rawDown[k]) return false;
		return true;
	}
};

static void flight() {
	std::fill(std::begin(held),std::end(held),false);
	Game g;
	CHECK(g.gate.done());
	g.press('W');
	CHECK(g.down['W'] && g.presses==1);
	g.press(VK_RSHIFT);
	g.press(VK_LMENU);
	held[VK_XBUTTON2]=true;
	g.send(message(WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON2)));
	CHECK(g.down[VK_SHIFT] && g.down[VK_MENU] && g.down[VK_XBUTTON2]);
	// The key that starts it: the game hears it, as its message comes before the camera does.
	g.press(VK_F7);
	g.gate.take(Take::Everything);
	CHECK(g.gate.owes() && !g.gate.done());
	// Somebody who only looks does not take it away.
	MSG first{},again{};
	CHECK(g.gate.release(first,nullptr,false) && g.gate.release(again,nullptr,false) && first.message==again.message && first.wParam==again.wParam);
	g.pump();
	CHECK(g.nothing_down() && !g.gate.owes());
	// Repeats, new keys, characters, buttons, the wheel.
	const int before=g.presses+g.repeats;
	g.press('W',true);
	g.press('E');
	g.let_go('E');
	held[VK_LBUTTON]=true;
	g.send(message(WM_LBUTTONDOWN));
	g.send(message(WM_CHAR,'e'));
	moved[2]=0;
	g.send(message(WM_MOUSEWHEEL,MAKEWPARAM(0,2*WHEEL_DELTA)));
	g.send(message(WM_MOUSEWHEEL,MAKEWPARAM(0,WORD(-WHEEL_DELTA))));
	g.gate.take(Take::Everything);
	CHECK(g.nothing_down() && g.presses+g.repeats==before && !g.characters && !g.looks && moved[2]==1);
	CHECK(g.gate.hidden('W') && g.gate.hidden(VK_LBUTTON) && g.gate.hidden('Q'));
	// Closing the game still works, and so does everything that is no input.
	CHECK(!g.gate.keep(message(WM_SYSKEYDOWN,VK_F4,1u<<29)) && !g.gate.keep(message(WM_CLOSE)) && !g.gate.keep(message(WM_SETCURSOR)));
	// W and the button are still held when it ends, and so is the key that ends it.
	g.let_go(VK_RSHIFT);
	g.let_go(VK_LMENU);
	g.let_go(VK_F7);
	held[VK_F7]=true;
	g.gate.take(Take::Nothing);
	g.send(message(WM_KEYDOWN,VK_F7,key_bits(VK_F7)));
	CHECK(!g.gate.done() && g.nothing_down());
	CHECK(g.gate.hidden('W') && !g.gate.hidden('Q') && g.gate.hidden(VK_LBUTTON));
	g.press('W',true);
	CHECK(g.nothing_down());
	// At once the game's again: whatever goes down from now on.
	g.press('D');
	CHECK(g.down['D'] && !g.gate.hidden('D'));
	g.let_go('D');
	g.let_go('W');
	held[VK_LBUTTON]=false;
	g.send(message(WM_LBUTTONUP));
	g.let_go(VK_F7);
	CHECK(g.nothing_down());
	g.press('W');
	CHECK(g.down['W'] && !g.gate.hidden('W'));
	g.let_go('W');
	held[VK_XBUTTON2]=false;
	g.gate.take(Take::Nothing);
	CHECK(g.nothing_down() && g.gate.done());
	const auto t=g.gate.totals();
	std::printf("messages: a flight kept %u messages and let go of %u keys\n",t.messages,t.released);
	CHECK(t.released==5 && g.gate.totals().messages==0);
}

// What is still in the queue when the camera comes and goes.
static void late() {
	std::fill(std::begin(held),std::end(held),false);
	Game g;
	g.press('W');
	g.press('A');
	// A was let go of before, but the game has not read it yet.
	held['A']=false;
	const MSG waiting=message(WM_KEYUP,'A',key_bits('A',true),5);
	g.gate.take(Take::Everything);
	g.send(waiting);
	CHECK(g.nothing_down());
	// A key went down and up between two looks.
	g.press('S');
	g.let_go('S');
	// D goes down in flight, and its message is read after it.
	held['D']=true;
	const MSG down=message(WM_KEYDOWN,'D',key_bits('D'),5);
	g.gate.take(Take::Nothing);
	g.send(down);
	CHECK(g.nothing_down());
	g.let_go('D');
	g.let_go('W');
	// A flight of a single frame in which the game read nothing.
	g.press('W');
	g.gate.take(Take::Nothing);
	g.gate.take(Take::Everything);
	g.gate.take(Take::Nothing);
	CHECK(!g.gate.done());
	g.pump();
	CHECK(g.nothing_down());
	g.press('W',true);
	CHECK(g.nothing_down());
	g.let_go('W');
	g.gate.take(Take::Nothing);
	CHECK(g.gate.done());
	// Twice in a row with the same key held: the game is told once.
	g.press('W');
	g.gate.take(Take::Everything);
	g.pump();
	g.gate.take(Take::Nothing);
	g.gate.take(Take::Everything);
	CHECK(!g.gate.owes());
	g.gate.take(Take::Nothing);
	g.let_go('W');
	// No frames come any more: the game has its input back by itself.
	g.gate.take(Take::Everything);
	CHECK(g.gate.keep(message(WM_KEYDOWN,'Z',key_bits('Z'))));
	Sleep(1100);
	CHECK(g.gate.taking()==Take::Nothing && !g.gate.keep(message(WM_KEYDOWN,'X',key_bits('X'))));
}

static void raw_input() {
	std::fill(std::begin(held),std::end(held),false);
	Game g;
	held['W']=true;
	g.raw(raw_key('W',false));
	held[VK_LBUTTON]=true;
	g.raw(raw_mouse(1,0,RI_MOUSE_LEFT_BUTTON_DOWN));
	CHECK(g.rawDown['W'] && g.rawDown[VK_LBUTTON] && g.looks==1);
	g.gate.take(Take::Everything);
	moved[0]=moved[1]=0;
	for (int i=0;i<10;++i) g.raw(raw_mouse(3,-2));
	CHECK(moved[0]==30 && moved[1]==-20 && g.looks==1);
	// There is no making up a raw release, so these two come through, and the repeats in between do not.
	g.raw(raw_key('W',false));
	held['W']=false;
	g.raw(raw_key('W',true));
	held[VK_LBUTTON]=false;
	g.raw(raw_mouse(0,0,RI_MOUSE_LEFT_BUTTON_UP));
	CHECK(!g.rawDown['W'] && !g.rawDown[VK_LBUTTON]);
	held['E']=true;
	g.raw(raw_key('E',false));
	g.raw(raw_mouse(0,0,RI_MOUSE_LEFT_BUTTON_DOWN));
	g.raw(raw_mouse(0,0,RI_MOUSE_LEFT_BUTTON_UP));
	CHECK(!g.rawDown['E'] && !g.rawDown[VK_LBUTTON]);
	g.gate.take(Take::Nothing);
	g.raw(raw_key('E',false));
	CHECK(!g.rawDown['E']);
	held['E']=false;
	g.raw(raw_key('E',true));
	g.raw(raw_mouse(5,5));
	CHECK(g.looks==2 && moved[0]==30);
	held['E']=true;
	g.raw(raw_key('E',false));
	CHECK(g.rawDown['E']);
	held['E']=false;
	g.raw(raw_key('E',true));
	// A gamepad's report goes through, as the game would keep the last one.
	RAWINPUT pad{};
	pad.header.dwType=RIM_TYPEHID;
	inputs[++g.id]=pad;
	g.gate.take(Take::Everything);
	CHECK(!g.gate.keep(message(WM_INPUT,RIM_INPUT,g.id)));

	// The same read in bulk.
	using QWORD=UINT64;
	std::vector<RAWINPUT> list{raw_mouse(7,1),raw_key('R',false),raw_mouse(1,1,RI_MOUSE_LEFT_BUTTON_DOWN),raw_key('R',true)};
	moved[0]=0;
	RAWINPUT *r=list.data();
	bool spaced=true;
	for (const auto &one:list) {spaced&=r==&one;r=NEXTRAWINPUTBLOCK(r);}
	CHECK(spaced);
	g.gate.buffer(list.data(),UINT(list.size()));
	for (const auto &one:list) g.hear(one);
	CHECK(moved[0]==8 && !g.rawDown['R'] && !g.rawDown[VK_LBUTTON] && g.looks==2);
	g.gate.take(Take::Nothing);
	std::vector<RAWINPUT> after{raw_mouse(7,1)};
	g.gate.buffer(after.data(),1);
	g.hear(after[0]);
	CHECK(g.looks==3);

	// Only the keys: the way of the mouse stays the game's.
	g.gate.take(Take::Keys);
	moved[0]=0;
	g.raw(raw_mouse(4,4));
	g.send(message(WM_MOUSEMOVE));
	g.press('W');
	CHECK(g.looks==5 && !moved[0] && !g.down['W']);
	g.gate.take(Take::Nothing);
	g.let_go('W');
}

static void gamepad() {
	std::fill(std::begin(held),std::end(held),false);
	Gate g(made_up);
	XINPUT_STATE real{};
	real.dwPacketNumber=70;
	real.Gamepad={WORD(XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_LEFT_THUMB),200,0,30000,-5,0,20000};
	auto ask=[&] {
		auto s=real;
		g.pad(0,s);
		return s;
	};
	auto s=ask();
	CHECK(!std::memcmp(&real,&s,sizeof s));
	g.take(Take::Everything);
	const auto flying=ask();
	constexpr XINPUT_GAMEPAD rest{};
	// Something changed for the game though the gamepad says the same as before.
	CHECK(!std::memcmp(&flying.Gamepad,&rest,sizeof rest) && flying.dwPacketNumber!=70);
	g.take(Take::Nothing);
	CHECK(!g.done());
	// What is held stays away until it is let go of, the rest is there at once.
	real.Gamepad.wButtons|=XINPUT_GAMEPAD_B;
	s=ask();
	CHECK(s.Gamepad.wButtons==XINPUT_GAMEPAD_B && !s.Gamepad.bLeftTrigger && !s.Gamepad.sThumbLX && !s.Gamepad.sThumbRY);
	real.Gamepad.wButtons=XINPUT_GAMEPAD_B;
	real.Gamepad.sThumbLX=100;
	s=ask();
	CHECK(!s.Gamepad.bLeftTrigger && s.Gamepad.sThumbLX==100 && !s.Gamepad.sThumbRY);
	real.Gamepad.wButtons=XINPUT_GAMEPAD_A;
	real.Gamepad.bLeftTrigger=0;
	real.Gamepad.sThumbRY=0;
	s=ask();
	CHECK(s.Gamepad.wButtons==XINPUT_GAMEPAD_A && s.dwPacketNumber==70);
	real.Gamepad={XINPUT_GAMEPAD_A,200,0,30000,-5,0,20000};
	s=ask();
	CHECK(!std::memcmp(&real,&s,sizeof s));
	g.take(Take::Nothing);
	CHECK(g.done());
	g.take(Take::Keys);
	s=ask();
	CHECK(s.Gamepad.sThumbRY==20000 && !s.Gamepad.sThumbLX && !s.Gamepad.wButtons);
	g.take(Take::Nothing);
	s=ask();
	CHECK(s.Gamepad.sThumbRY==20000 && !s.Gamepad.sThumbLX);
}

static void keyboard_state() {
	std::fill(std::begin(held),std::end(held),false);
	Gate g(made_up);
	held['W']=held[VK_LCONTROL]=true;
	BYTE states[256]{};
	states['W']=0x81;
	states[VK_CONTROL]=states[VK_LCONTROL]=0x80;
	states[VK_CAPITAL]=1;
	BYTE same[256];
	std::copy(std::begin(states),std::end(states),same);
	g.keyboard(states);
	CHECK(!std::memcmp(states,same,256));
	g.take(Take::Everything);
	g.keyboard(states);
	CHECK(states['W']==1 && !states[VK_CONTROL] && !states[VK_LCONTROL] && states[VK_CAPITAL]==1);
	g.take(Take::Nothing);
	CHECK(g.hidden(VK_CONTROL) && !g.hidden(VK_SHIFT));
	held[VK_LCONTROL]=held['W']=false;
	CHECK(!g.hidden(VK_CONTROL));
	// Names of the keys with more than one place.
	for (const int key:{VK_LSHIFT,VK_RSHIFT,VK_LCONTROL,VK_RCONTROL,VK_LMENU,VK_RMENU,VK_LEFT,VK_DELETE,VK_NUMPAD4,int('W')}) {
		std::fill(std::begin(held),std::end(held),false);
		Gate one(made_up);
		held[key]=true;
		one.take(Take::Everything);
		MSG up{};
		CHECK(one.release(up,nullptr,true) && up.message==WM_KEYUP && Mira::Camera::key_of(up)==key);
		one.take(Take::Nothing);
	}
}

int main() {
	flight();
	late();
	raw_input();
	gamepad();
	keyboard_state();
	std::printf(failures?"%d failures\n":"camera input: all passed\n",failures);
	return failures?1:0;
}
