// mira-options.ini, mira-binds.ini and the spelling of keys.

#include "../../DirectX11/Mira/Options.cpp"

#include <cstdio>

using namespace Mira;

#define CHECK(x) do { if (!(x)) { printf("options line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {

bool known(std::string_view name)
{
	static const std::set<std::string_view> keys{"f5", "f10", "f11", "ctrl", "alt", "shift", "up", "xb_a", "a"};
	return keys.contains(name);
}

int keys()
{
	CHECK(plain_chord("  no_modifiers   VK_F10 ") == "no_modifiers f10" && plain_chord("Ctrl NO_VK_UP\tXB_A") == "ctrl no_up xb_a");
	CHECK(plain_chord("").empty() && plain_chord("  ").empty());
	CHECK(pressed_keys("no_modifiers ctrl f10") == (std::vector<std::string>{"ctrl", "f10"}) && pressed_keys("no_a").empty());
	return 0;
}

int options()
{
	Options o;
	std::vector<std::string> unknown;
	const auto read = [&](std::string_view text) {
		unknown.clear();
		return read_options(text, known, o, unknown);
	};
	CHECK(read("").empty() && o.control_pipe && !o.menu_only && o.mods_key.empty() && o.reload_key.empty());
	CHECK(read("\xef\xbb\xbf; note\r\n[Mira]\r\nmods_key = VK_F11\r\nmenu_only=on\r\ncontrol_pipe = off\r\nreload_key=ctrl f5\r\nlater=1\r\n").empty());
	// A key alone wants the modifiers up, one with a modifier is taken as written.
	CHECK(o.mods_key == "no_modifiers f11" && o.reload_key == "ctrl f5" && o.menu_only && !o.control_pipe);
	CHECK(unknown == std::vector<std::string>{"later"});
	// A mistake keeps everything as it was and names the line.
	for (const char *bad : {"[mira]\nmenu_only=off\nmods_key=f99", "[mira]\nmenu_only=yes", "[mira]\nmenu_only", "[mira]\nmods_key=ctrl",
	     "[mira]\nmods_key=no_f11", "[mira]\nmenu_only=off\nmenu_only=off", "[mira]\nmods_key="}) {
		const auto error = read(bad);
		if (!error.starts_with("line ") || !o.menu_only || o.mods_key != "no_modifiers f11") {
			printf("options accepts: %s\n", bad);
			return 1;
		}
	}
	CHECK(!read(std::string_view("[mira]\0", 7)).empty() && !read(std::string(MaxFile + 1, ' ')).empty());
	// Sections of others are theirs, and off clears a key.
	CHECK(read("[other]\nmods_key=nonsense\n[mira]\nmods_key=off\n").empty() && o.mods_key.empty() && !o.menu_only && o.control_pipe);
	return 0;
}

int binds()
{
	std::vector<std::string> errors;
	const auto list = read_binds(
		"[BindIdle]\nkey=f5\nfile=Mods/Pack/Body.ini\ntrack=Idle\n"
		"[BindSlow]\nkey=ctrl f5\nfile=Mods\\Pack\\body.ini\naction=speed\nspeed=0.5\n"
		"[BindShort]\nkey=alt f5\nfile=a.ini\nspeed=2\n"
		"[BindCoat]\nkey=XB_A\nfile=Mods\\Pack\\coat.ini\nsection=KeyCoat\n"
		"[BindBack]\nkey=no_modifiers up\nfile=Mods\\Pack\\coat.ini\nsection=KeyCoat\naction=back\n", known, errors);
	CHECK(errors.empty() && list.size() == 5);
	CHECK(list[0].name == "idle" && list[0].key == "no_modifiers f5" && list[0].file == "mods\\pack\\body.ini" && list[0].track == "Idle" &&
	      list[0].action == Bind::Toggle);
	CHECK(list[1].action == Bind::Speed && list[1].speed == .5f && list[1].key == "ctrl f5" && list[2].action == Bind::Speed && list[2].speed == 2);
	CHECK(list[3].section == "keycoat" && list[3].action == Bind::Press && list[3].key == "no_modifiers xb_a" && list[4].action == Bind::Back &&
	      list[4].key == "no_modifiers up");
	for (const char *bad : {"[Bind]\nfile=a.ini", "[Bind]\nkey=f5", "[Bind]\nkey=f99\nfile=a.ini", "[Bind]\nkey=f5\nkey=f5\nfile=a.ini",
	     "[Bind]\nkey=f5\nfile=a.ini\ntrack=a\nsection=b", "[Bind]\nkey=f5\nfile=a.ini\naction=jump", "[Bind]\nkey=f5\nfile=a.ini\nspeed=5",
	     "[Bind]\nkey=f5\nfile=a.ini\naction=play\nspeed=1", "[Bind]\nkey=f5\nfile=a.ini\nsection=k\naction=pause", "[Other]\nkey=f5\nfile=a.ini",
	     "[Bind]\nkey=f5\nfile=a.ini\ncolour=red", "key=f5"}) {
		errors.clear();
		// The mistake costs only that bind.
		const auto left = read_binds(std::string(bad) + "\n[BindGood]\nkey=f5\nfile=a.ini\n", known, errors);
		if (errors.size() != 1 || left.size() != 1 || left[0].name != "good") {
			printf("binds accepts: %s\n", bad);
			return 1;
		}
	}
	return 0;
}

}

int main()
{
	return keys() || options() || binds();
}
