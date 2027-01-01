#include "CameraSettings.h"
#include <charconv>
#include <cmath>
#include <utility>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Mira::Camera {
namespace {
constexpr std::string_view blank=" \t\r";
std::string_view trim(std::string_view s) {
	const auto start=s.find_first_not_of(blank);
	return start==s.npos?std::string_view{}:s.substr(start,s.find_last_not_of(blank)-start+1);
}
struct Named {std::string_view name;int code;};
constexpr Named special[]={
	{"lbutton",VK_LBUTTON},{"rbutton",VK_RBUTTON},{"mbutton",VK_MBUTTON},{"xbutton1",VK_XBUTTON1},{"xbutton2",VK_XBUTTON2},
	{"back",VK_BACK},{"tab",VK_TAB},{"return",VK_RETURN},{"shift",VK_SHIFT},{"control",VK_CONTROL},{"alt",VK_MENU},{"menu",VK_MENU},
	{"lshift",VK_LSHIFT},{"rshift",VK_RSHIFT},{"lcontrol",VK_LCONTROL},{"rcontrol",VK_RCONTROL},{"lmenu",VK_LMENU},{"rmenu",VK_RMENU},
	{"pause",VK_PAUSE},{"capital",VK_CAPITAL},{"escape",VK_ESCAPE},{"space",VK_SPACE},{"prior",VK_PRIOR},{"next",VK_NEXT},
	{"end",VK_END},{"home",VK_HOME},{"left",VK_LEFT},{"up",VK_UP},{"right",VK_RIGHT},{"down",VK_DOWN},
	{"insert",VK_INSERT},{"delete",VK_DELETE},{"multiply",VK_MULTIPLY},{"add",VK_ADD},{"subtract",VK_SUBTRACT},
	{"decimal",VK_DECIMAL},{"divide",VK_DIVIDE},{"numlock",VK_NUMLOCK},{"scroll",VK_SCROLL},
	{"oem_1",VK_OEM_1},{"oem_2",VK_OEM_2},{"oem_3",VK_OEM_3},{"oem_4",VK_OEM_4},{"oem_5",VK_OEM_5},{"oem_6",VK_OEM_6},{"oem_7",VK_OEM_7},
	{"oem_plus",VK_OEM_PLUS},{"oem_minus",VK_OEM_MINUS},{"oem_comma",VK_OEM_COMMA},{"oem_period",VK_OEM_PERIOD},
};
int key_code(std::string_view name) {
	if (name.starts_with("vk_")) name.remove_prefix(3);
	if (name.size()==1) {
		const char c=name[0];
		if (c>='0' && c<='9') return c;
		if (c>='a' && c<='z') return c-'a'+'A';
		return 0;
	}
	auto numbered=[&](std::string_view prefix,int low,int high,int first) {
		int n{};
		if (!name.starts_with(prefix)) return 0;
		const auto [end,ec]=std::from_chars(name.data()+prefix.size(),name.data()+name.size(),n);
		return ec==std::errc{} && end==name.data()+name.size() && n>=low && n<=high?first+n-low:0;
	};
	if (const int f=numbered("f",1,24,VK_F1)) return f;
	if (const int n=numbered("numpad",0,9,VK_NUMPAD0)) return n;
	for (const auto &k:special) if (k.name==name) return k.code;
	return 0;
}
// Where the input cannot be taken from the game, and while the camera rests, it
// hears the same keys. So the defaults stay away from those it uses.
constexpr const char *defaults[KeyCount]={"numpad8","numpad5","numpad4","numpad6","numpad9","numpad7","numpad1","numpad3",
	"left","right","up","down","add","subtract","numpad0","decimal","home","","",
	"insert","end","delete","","","multiply","",""};

bool number(std::string_view text,float low,float high,float &out) {
	float value{};
	const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),value);
	if (ec!=std::errc{} || end!=text.data()+text.size() || !(value>=low && value<=high)) return false;
	out=value;
	return true;
}
bool flag(std::string_view value,bool &out) {
	if (value!="on" && value!="off") return false;
	out=value=="on";
	return true;
}
template<class T,size_t N>
bool choice(std::string_view text,const std::string_view (&names)[N],T &out) {
	for (size_t i=0;i<N;++i) if (text==names[i]) {
		out=static_cast<T>(i);
		return true;
	}
	return false;
}
bool chord(std::string_view value,Pad::Bindings &bindings) {
	const auto plus=value.find('+');
	auto &keys=bindings.chord;
	return plus!=value.npos && choice(value.substr(0,plus),Pad::names,keys[0]) &&
		choice(value.substr(plus+1),Pad::names,keys[1]) && keys[0] && keys[1] && keys[0]!=keys[1];
}
constexpr std::string_view shots[]={"off","orbit","crane","truck"},modes[]={"normal","dolly_zoom"},places[]={"world","view"},
	takes[]={"off","keys","on"},noFades[]={"off","camera","on"};

// off means 0.
struct Number {std::string_view name;float low,high;bool off;float Settings::*field;float Speeds::*speed;};
constexpr Number numbers[]={
	{"move_speed",.001f,1000,false,nullptr,&Speeds::move},{"turn_speed",0,720,false,nullptr,&Speeds::turn},
	{"roll_speed",0,720,false,nullptr,&Speeds::roll},{"wheel_zoom",1,10,false,nullptr,&Speeds::wheel},
	{"mouse_turn",0,10,false,nullptr,&Speeds::mouse},
	{"smoothing",0,1,false,&Settings::smoothing},{"shake",0,1,false,&Settings::shake},{"fov",10,maxFov,true,&Settings::fov},
	{"fov_offset",-90,90,true,&Settings::fovOffset},{"max_distance",.1f,1000,true,&Settings::maxDistance},
	{"max_turn",1,180,true,&Settings::maxTurn},{"path_segment",minSegment,maxSegment,false,&Settings::pathSegment},
	{"path_subject_distance",minSubject,maxSubject,false,&Settings::pathSubjectDistance},
	{"path_target_fov",minFov,maxFov,false,&Settings::pathTargetFov},
	{"shot_speed",-maxShotSpeed,maxShotSpeed,false,&Settings::shotSpeed},{"shot_seconds",0,maxShotSeconds,false,&Settings::shotSeconds},
	{"shot_height",0,maxShotHeight,false,&Settings::shotHeight},{"subject_distance",minSubject,maxSubject,false,&Settings::subjectDistance},
};
struct Flag {std::string_view name;bool Settings::*field;};
constexpr Flag flags[]={
	{"enabled",&Settings::enabled},{"pad",&Settings::pad},{"pad_toggle",&Settings::padToggle},{"follow",&Settings::follow},
	{"turn_with_game",&Settings::turnWithGame},{"path",&Settings::path},{"path_loop",&Settings::pathLoop},{"path_ease",&Settings::pathEase},
};
}

Settings::Settings() {
	for (unsigned k=0;k<KeyCount;++k) keys[k]=key_code(defaults[k]);
}

std::optional<Settings> parse_settings(std::string_view text,std::string &error) {
	unsigned lineNumber=0;
	auto invalid=[&](std::string_view what) {
		error=(lineNumber?"line "+std::to_string(lineNumber)+": ":std::string{})+std::string(what);
		return std::optional<Settings>{};
	};
	if (text.size()>16384) return invalid("larger than 16 KiB");
	if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
	Settings s;
	bool section=false;
	std::vector<std::string_view> seen;
	while (!text.empty()) {
		const auto end=text.find('\n');
		auto line=trim(text.substr(0,end));
		text.remove_prefix(end==text.npos?text.size():end+1);
		++lineNumber;
		if (line.empty() || line.front()==';' || line.front()=='#') continue;
		if (!section && line=="[camera]") {
			section=true;
			continue;
		}
		const auto eq=line.find('=');
		if (!section || eq==line.npos) return invalid(section?"no = here":"no [camera] section above");
		const auto key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
		if (std::find(seen.begin(),seen.end(),key)!=seen.end()) return invalid(std::string(key)+" is set twice");
		seen.push_back(key);
		bool ok=false,found=true;
		if (const auto f=std::find_if(std::begin(flags),std::end(flags),[&](auto &x) {return x.name==key;});f!=std::end(flags))
			ok=flag(value,s.*f->field);
		else if (const auto n=std::find_if(std::begin(numbers),std::end(numbers),[&](auto &x) {return x.name==key;});n!=std::end(numbers)) {
			auto &out=n->speed?s.speeds.*n->speed:s.*n->field;
			if (n->off && value=="off") {
				out=0;
				ok=true;
			} else ok=number(value,n->low,n->high,out);
		}
		else if (key=="mouse_invert_y") ok=flag(value,s.speeds.invert);
		else if (key=="path_mode") {
			unsigned mode{};
			ok=choice(value,modes,mode);
			s.dollyZoom=mode==1;
		}
		else if (key=="path_place") {
			unsigned place{};
			ok=choice(value,places,place);
			s.pathHere=place==1;
		}
		else if (key=="shot") ok=choice(value,shots,s.shot);
		else if (key=="take_input") ok=choice(value,takes,s.take);
		else if (key=="no_fade") ok=choice(value,noFades,s.noFade);
		else if (key=="pad_chord") ok=chord(value,s.buttons);
		else if (key=="pad_move") ok=choice(value,Pad::sticks,s.buttons.move);
		else if (key=="pad_turn") ok=choice(value,Pad::sticks,s.buttons.turn);
		else if (const auto b=std::find(std::begin(Pad::fields),std::end(Pad::fields),key);b!=std::end(Pad::fields))
			ok=choice(value,Pad::names,s.buttons.buttons[b-std::begin(Pad::fields)]);
		else if (const auto k=std::find(std::begin(keyNames),std::end(keyNames),key);k!=std::end(keyNames)) {
			auto &code=s.keys[k-std::begin(keyNames)];
			code=value=="off"?0:key_code(value);
			// F10 reloads the runtime.
			ok=value=="off" || (code && code!=VK_F10);
		}
		else found=false;
		if (!found) return invalid("unknown key "+std::string(key));
		if (!ok) return invalid(std::string(key)+" does not take "+(value.empty()?std::string("an empty value"):std::string(value)));
	}
	lineNumber=0;
	if (!section) return invalid("no [camera] section");
	if (s.buttons.move!=Pad::Stick::Off && s.buttons.move==s.buttons.turn) return invalid("pad_move and pad_turn share a stick");
	uint32_t assigned{};
	for (const auto button:s.buttons.buttons) if (button!=Pad::Off) {
		if (assigned&(1u<<button)) return invalid("two gamepad actions share "+std::string(Pad::names[button]));
		assigned|=1u<<button;
	}
	// Without keyframes or a shot their keys stay free for other actions.
	if (!s.path) for (const auto k:pathKeys) s.keys[k]=0;
	if (s.shot==ShotKind::Off) s.keys[ShotKey]=0;
	for (unsigned a=0;a<KeyCount;++a)
		for (unsigned b=a+1;b<KeyCount;++b)
			if (s.keys[a] && s.keys[a]==s.keys[b])
				return invalid(std::string(keyNames[a])+" and "+std::string(keyNames[b])+" share a key");
	return s;
}

namespace {
constexpr std::string_view foreignHeader="BE_CAMERA_PATH";
// Farther from the origin a float no longer holds centimetres.
constexpr double maxCoordinate=1e5;
}

std::string format_path(std::span<const WorldPose> keys) {
	std::string out="; Mira camera path: position x y z in metres, rotation x y z w, vertical field of view\n";
	auto add=[&](auto value,char end) {
		char text[32];
		out.append(text,std::to_chars(text,std::end(text),value).ptr);
		out+=end;
	};
	for (const auto &k:keys) {
		// A tenth of a millimetre.
		for (const double v:{k.position.x,k.position.y,k.position.z}) add(std::round(v*1e4)/1e4,' ');
		for (const float v:{k.rotation.x,k.rotation.y,k.rotation.z,k.rotation.w}) add(v,' ');
		add(k.fov,'\n');
	}
	return out;
}

std::optional<std::vector<WorldPose>> parse_path(std::string_view text) {
	if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
	std::vector<WorldPose> keys;
	for (bool first=true;!text.empty();) {
		const auto end=text.find('\n');
		auto line=trim(text.substr(0,end));
		text.remove_prefix(end==text.npos?text.size():end+1);
		if (line.empty() || line.front()==';' || line.front()=='#') continue;
		if (std::exchange(first,false) && line.starts_with(foreignHeader)) {
			if (trim(line.substr(foreignHeader.size()))!="1") return {};
			continue;
		}
		double row[8]{};
		size_t count=0;
		constexpr std::string_view gap=" \t,";
		while (!line.empty()) {
			const auto stop=line.find_first_of(gap);
			const auto word=line.substr(0,stop);
			line=stop==line.npos?std::string_view{}:line.substr(std::min(line.find_first_not_of(gap,stop),line.size()));
			if (count==std::size(row)) return {};
			const auto [at,ec]=std::from_chars(word.data(),word.data()+word.size(),row[count]);
			if (ec!=std::errc{} || at!=word.data()+word.size() || !std::isfinite(row[count])) return {};
			++count;
		}
		const Quat q{float(row[3]),float(row[4]),float(row[5]),float(row[6])};
		const auto size=dot(q,q);
		if (count!=std::size(row) || !(size>0.9f && size<1.1f) || !(row[7]>=minFov && row[7]<=maxFov) ||
			std::max({std::abs(row[0]),std::abs(row[1]),std::abs(row[2])})>maxCoordinate ||
			keys.size()==maxKeyframes) return {};
		keys.push_back({{row[0],row[1],row[2]},normalize(q),float(row[7])});
	}
	if (keys.empty()) return {};
	return keys;
}
}
