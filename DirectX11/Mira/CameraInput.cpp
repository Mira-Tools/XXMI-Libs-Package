#include "CameraInput.h"
#include <algorithm>
#include <cmath>
#include <iterator>

namespace Mira::Camera {
namespace {
constexpr int buttons[]={VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
bool generic(int key) {return key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU;}
// Messages name the modifiers without a side and tell it apart.
int sided(int key,UINT scan,bool extended) {
	switch (key) {
	case VK_SHIFT: return scan==0x36?VK_RSHIFT:VK_LSHIFT;
	case VK_CONTROL: return extended?VK_RCONTROL:VK_LCONTROL;
	case VK_MENU: return extended?VK_RMENU:VK_LMENU;
	default: return key;
	}
}
int unsided(int key) {
	switch (key) {
	case VK_LSHIFT: case VK_RSHIFT: return VK_SHIFT;
	case VK_LCONTROL: case VK_RCONTROL: return VK_CONTROL;
	case VK_LMENU: case VK_RMENU: return VK_MENU;
	default: return key;
	}
}
int key_of(const MSG &m) {return sided(int(m.wParam&0xff),UINT(m.lParam>>16)&0xff,(m.lParam>>24&1)!=0);}
int key_of(const RAWKEYBOARD &k) {return sided(k.VKey&0xff,k.MakeCode,(k.Flags&RI_KEY_E0)!=0);}
// The button of a message and whether it goes down, or 0.
int button_of(const MSG &m,bool &down) {
	switch (m.message) {
	case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: down=true;return VK_LBUTTON;
	case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: down=true;return VK_RBUTTON;
	case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: down=true;return VK_MBUTTON;
	case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: down=true;return HIWORD(m.wParam)==XBUTTON2?VK_XBUTTON2:VK_XBUTTON1;
	case WM_LBUTTONUP: down=false;return VK_LBUTTON;
	case WM_RBUTTONUP: down=false;return VK_RBUTTON;
	case WM_MBUTTONUP: down=false;return VK_MBUTTON;
	case WM_XBUTTONUP: down=false;return HIWORD(m.wParam)==XBUTTON2?VK_XBUTTON2:VK_XBUTTON1;
	default: return 0;
	}
}
constexpr struct {USHORT down,up;int key;} rawButtons[]={
	{RI_MOUSE_LEFT_BUTTON_DOWN,RI_MOUSE_LEFT_BUTTON_UP,VK_LBUTTON},{RI_MOUSE_RIGHT_BUTTON_DOWN,RI_MOUSE_RIGHT_BUTTON_UP,VK_RBUTTON},
	{RI_MOUSE_MIDDLE_BUTTON_DOWN,RI_MOUSE_MIDDLE_BUTTON_UP,VK_MBUTTON},{RI_MOUSE_BUTTON_4_DOWN,RI_MOUSE_BUTTON_4_UP,VK_XBUTTON1},
	{RI_MOUSE_BUTTON_5_DOWN,RI_MOUSE_BUTTON_5_UP,VK_XBUTTON2}};
// Whether the process reads the mouse as raw input. Then the cursor's way says the same again, only worse.
bool reads_raw_mouse() {
	RAWINPUTDEVICE list[16];
	UINT room=UINT(std::size(list));
	const UINT found=GetRegisteredRawInputDevices(list,&room,sizeof list[0]);
	return found!=UINT(-1) && std::any_of(list,list+found,[](const auto &d) {return d.usUsagePage==1 && d.usUsage==2;});
}
}

Take Gate::taking() const {
	const auto what=now.load(std::memory_order_acquire);
	return what!=Take::Nothing && GetTickCount64()-seen.load(std::memory_order_relaxed)<1000?what:Take::Nothing;
}

void Gate::take(Take what) {
	seen.store(GetTickCount64(),std::memory_order_relaxed);
	const auto before=now.load(std::memory_order_relaxed);
	if (before==what && settled.load(std::memory_order_relaxed)) return;
	std::lock_guard hold(lock);
	if (before==Take::Nothing && what!=Take::Nothing) {
		// Whatever is held now the game has seen, except what it was never told about.
		Keys held;
		for (int k=1;k<255;++k) if (k!=VK_CANCEL && !generic(k) && system.down(k)) held.set(size_t(k));
		due|=held&~unknown;
		rawKnown=held&~rawUnknown;
		unknown=held;
		began=GetTickCount();
		raw=reads_raw_mouse();
		placed=false;
		pending.store(due.any(),std::memory_order_relaxed);
	} else if (before!=Take::Nothing && what==Take::Nothing) {
		ended=GetTickCount();
		// Also those whose message is still on its way.
		for (int k=1;k<255;++k) if (k!=VK_CANCEL && !generic(k) && system.down(k)) unknown.set(size_t(k));
	}
	now.store(what,std::memory_order_release);
	settle();
}

void Gate::settle() {
	if (now.load(std::memory_order_relaxed)==Take::Nothing) {
		for (int k=1;k<255;++k) if ((unknown[size_t(k)] || rawUnknown[size_t(k)]) && !system.down(k)) {
			unknown.reset(size_t(k));
			rawUnknown.reset(size_t(k));
		}
		// Nobody asked for messages since: then nobody waits for these either.
		if (due.any() && GetTickCount()-began>2000) {
			due.reset();
			pending.store(false,std::memory_order_relaxed);
		}
	}
	const bool padHeld=std::any_of(std::begin(pads),std::end(pads),[](const Pad &p) {return p.masked;});
	settled.store(now.load(std::memory_order_relaxed)==Take::Nothing && unknown.none() && rawUnknown.none() && due.none() && !padHeld,
		std::memory_order_relaxed);
}

bool Gate::done() {
	std::lock_guard hold(lock);
	settle();
	// A gamepad that the game does not ask for any more is nothing to wait for.
	return now.load(std::memory_order_relaxed)==Take::Nothing && unknown.none() && rawUnknown.none() && due.none() &&
		(settled.load(std::memory_order_relaxed) || GetTickCount()-ended>2000);
}

bool Gate::keep(const MSG &m) {
	const bool key=m.message>=WM_KEYFIRST && m.message<=WM_KEYLAST,mouse=m.message>=WM_MOUSEFIRST && m.message<=WM_MOUSELAST;
	if (!key && !mouse && m.message!=WM_INPUT) return false;
	Take what;
	const bool on=taken(what);
	if (!on && settled.load(std::memory_order_relaxed)) return false;
	if (m.message==WM_INPUT) {
		RAWINPUT r{};
		if (!system.raw(m.lParam,r)) return on;
		std::lock_guard hold(lock);
		const bool kept=keep_raw(r,on?what:Take::Nothing);
		count.messages+=kept;
		return kept;
	}
	std::lock_guard hold(lock);
	// From before the change, though it is only read now.
	const auto older=[&](DWORD than) {return LONG(m.time-than)<=0;};
	bool down=false,kept=false;
	int k=0;
	switch (m.message) {
	case WM_KEYDOWN: case WM_SYSKEYDOWN:
		k=key_of(m);
		// Alt+F4 closes the game, whoever flies.
		if (m.message==WM_SYSKEYDOWN && m.wParam==VK_F4) return false;
		kept=on || (unknown[size_t(k)] && ((m.lParam>>30&1) || older(ended)));
		unknown.set(size_t(k),kept);
		break;
	case WM_KEYUP: case WM_SYSKEYUP:
		// One that the game saw go down, and up before the camera knew of it, has to come up for the game as well.
		k=key_of(m);
		kept=unknown[size_t(k)];
		unknown.reset(size_t(k));
		break;
	case WM_MOUSEMOVE:
		if (!on || what==Take::Keys) return false;
		kept=true;
		++count.moves;
		if (!raw) {
			if (placed) system.moved(float(m.pt.x-at.x),float(m.pt.y-at.y),0);
			at=m.pt;
			placed=true;
		}
		break;
	case WM_MOUSEWHEEL:
		kept=on;
		if (kept) system.moved(0,0,float(GET_WHEEL_DELTA_WPARAM(m.wParam))/WHEEL_DELTA);
		break;
	case WM_MOUSEHWHEEL: kept=on;break;
	default:
		if ((k=button_of(m,down))!=0) {
			kept=down?on || (unknown[size_t(k)] && older(ended)):bool(unknown[size_t(k)]);
			unknown.set(size_t(k),kept && down);
		} else kept=on; // characters
	}
	count.messages+=kept;
	return kept;
}

bool Gate::keep_raw(const RAWINPUT &r,Take what) {
	const bool on=what!=Take::Nothing;
	if (r.header.dwType==RIM_TYPEKEYBOARD) {
		const auto &k=r.data.keyboard;
		if (!k.VKey || k.VKey>=255) return on;
		const size_t key=size_t(key_of(k));
		if (k.Flags&RI_KEY_BREAK) {
			const bool kept=rawUnknown[key];
			rawUnknown.reset(key);
			rawKnown.reset(key);
			return kept;
		}
		if (on && !rawKnown[key]) rawUnknown.set(key);
		return on || rawUnknown[key];
	}
	// Gamepads that are read as raw input would keep their last state if their reports stopped coming.
	if (r.header.dwType!=RIM_TYPEMOUSE) return false;
	const auto &m=r.data.mouse;
	bool needed=false; // for a button that the game saw go down
	for (const auto &b:rawButtons) {
		const size_t key=size_t(b.key);
		if (m.usButtonFlags&b.down) rawUnknown.set(key,on);
		if (m.usButtonFlags&b.up) {
			needed|=!rawUnknown[key];
			rawUnknown.reset(key);
		}
	}
	if (!on || needed) return false;
	if (what==Take::Keys) return m.usButtonFlags!=0;
	++count.moves;
	if (!(m.usFlags&MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) system.moved(float(m.lLastX),float(m.lLastY),0);
	return true;
}

bool Gate::release(MSG &m,HWND window,bool remove) {
	std::lock_guard hold(lock);
	size_t key=0;
	while (key<due.size() && !due[key]) ++key;
	if (key==due.size()) {
		pending.store(false,std::memory_order_relaxed);
		return false;
	}
	m={};
	m.hwnd=window;
	m.time=GetTickCount();
	GetCursorPos(&m.pt);
	if (std::find(std::begin(buttons),std::end(buttons),int(key))!=std::end(buttons)) {
		POINT p=m.pt;
		ScreenToClient(window,&p);
		m.lParam=MAKELPARAM(p.x,p.y);
		m.message=key==VK_LBUTTON?WM_LBUTTONUP:key==VK_RBUTTON?WM_RBUTTONUP:key==VK_MBUTTON?WM_MBUTTONUP:WM_XBUTTONUP;
		if (m.message==WM_XBUTTONUP) m.wParam=MAKEWPARAM(0,key==VK_XBUTTON2?XBUTTON2:XBUTTON1);
	} else {
		// Alt as well: as a key of the system its release alone would open the menu of the window.
		const UINT scan=MapVirtualKeyW(UINT(key),MAPVK_VK_TO_VSC_EX);
		const bool extended=(scan&0xff00)==0xe000 || (scan&0xff00)==0xe100;
		m.message=WM_KEYUP;
		m.wParam=WPARAM(unsided(int(key)));
		m.lParam=LPARAM(1u|(scan&0xff)<<16|UINT(extended)<<24|3u<<30);
	}
	if (remove) {
		due.reset(key);
		++count.released;
		pending.store(due.any(),std::memory_order_relaxed);
	}
	return true;
}

bool Gate::hidden(int key) {
	Take what;
	const bool on=taken(what);
	if (!on && settled.load(std::memory_order_relaxed)) return false;
	std::lock_guard hold(lock);
	const auto held=[&](int k) {return unknown[size_t(k)] && system.down(k);};
	const bool yes=on || (key>0 && key<255 && (key==VK_SHIFT?held(VK_LSHIFT) || held(VK_RSHIFT):key==VK_CONTROL?held(VK_LCONTROL) || held(VK_RCONTROL):
		key==VK_MENU?held(VK_LMENU) || held(VK_RMENU):held(key)));
	count.questions+=yes;
	return yes;
}

void Gate::keyboard(BYTE (&states)[256]) {
	Take what;
	const bool on=taken(what);
	if (!on && settled.load(std::memory_order_relaxed)) return;
	// The low bit tells a lock that is switched on, which is no key that is held.
	for (int k=1;k<255;++k) if ((states[k]&0x80) && hidden(k)) states[k]&=0x7f;
}

void Gate::pad(DWORD index,XINPUT_STATE &state) {
	if (index>=XUSER_MAX_COUNT) return;
	Take what;
	const bool on=taken(what);
	std::lock_guard hold(lock);
	auto &p=pads[index];
	if (!on && !p.masked) return;
	auto &g=state.Gamepad;
	const auto away=[](SHORT x,SHORT y,int dead) {return float(x)*x+float(y)*y>float(dead)*dead;};
	const Pad held{g.wButtons,g.bLeftTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD,g.bRightTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD,
		away(g.sThumbLX,g.sThumbLY,XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE),away(g.sThumbRX,g.sThumbRY,XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE)};
	// Afterwards whatever was held then, until it is let go of.
	p.buttons=WORD(held.buttons&(on?0xffff:p.buttons));
	p.left=held.left && (on || p.left);
	p.right=held.right && (on || p.right);
	p.moves=held.moves && (on || p.moves);
	p.looks=held.looks && (on?what==Take::Everything:p.looks);
	p.masked=on || p.buttons || p.left || p.right || p.moves || p.looks;
	g.wButtons&=WORD(on?0:~p.buttons);
	if (on || p.left) g.bLeftTrigger=0;
	if (on || p.right) g.bRightTrigger=0;
	if (on || p.moves) g.sThumbLX=g.sThumbLY=0;
	if (on?what==Take::Everything:p.looks) g.sThumbRX=g.sThumbRY=0;
	// The number only says that something changed, and it did.
	state.dwPacketNumber^=p.masked?0x80000000u:0u;
	count.pads+=p.masked;
}

void Gate::buffer(RAWINPUT *first,UINT total) {
	Take what;
	const bool on=taken(what);
	if (!on && settled.load(std::memory_order_relaxed)) return;
	using QWORD=UINT64; // NEXTRAWINPUTBLOCK
	std::lock_guard hold(lock);
	auto *r=first;
	for (UINT i=0;i<total;++i,r=NEXTRAWINPUTBLOCK(r)) {
		if (!keep_raw(*r,on?what:Take::Nothing)) continue;
		++count.messages;
		// Still a record of its kind, in which nothing happens.
		if (r->header.dwType==RIM_TYPEMOUSE) r->data.mouse={};
		else {
			r->data.keyboard.Flags|=RI_KEY_BREAK;
			r->data.keyboard.VKey=r->data.keyboard.MakeCode=0;
		}
	}
}

Gate::Totals Gate::totals() {
	std::lock_guard hold(lock);
	return std::exchange(count,{});
}
}
