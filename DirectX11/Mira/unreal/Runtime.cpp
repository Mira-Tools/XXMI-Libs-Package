#include "Runtime.h"

#include "Layer.h"
#include "../Control.h"
#include "../Host.h"
#include "../SettingsFiles.h"

#include "../../globals.h"

namespace Mira::Unreal {
namespace {

constexpr const wchar_t *Game = L"Client-Win64-Shipping.exe";

bool is_game()
{
	static const bool yes = [] {
		wchar_t path[1024];
		const std::wstring_view name(path, GetModuleFileNameW(nullptr, path, DWORD(std::size(path))));
		const size_t slash = name.rfind(L'\\');
		return !_wcsicmp(std::wstring(name.substr(slash == name.npos ? 0 : slash + 1)).c_str(), Game);
	}();
	return yes;
}

std::filesystem::path folder()
{
	wchar_t path[1024];
	return std::filesystem::path(std::wstring(path, GetModuleFileNameW(migoto_handle, path, DWORD(std::size(path))))).parent_path();
}

std::vector<std::unique_ptr<Feature>> &registered()
{
	static auto &features = *new std::vector<std::unique_ptr<Feature>>;
	return features;
}

// What the other threads have to say. The log belongs to the one that presents.
struct Lines {
	std::mutex lock;
	std::vector<std::string> waiting;
};
Lines &lines()
{
	static Lines &all = *new Lines;
	return all;
}

std::atomic<Layer *> made = nullptr;

Layer &layer()
{
	if (Layer *const there = made)
		return *there;
	Environment env;
	env.folder = folder();
	env.version = GetHost().version;
	env.log = [](const std::string &line) {
		auto &[lock, waiting] = lines();
		std::lock_guard hold(lock);
		waiting.push_back(line);
	};
	// Never destroyed, as the game's thread can outlast the static objects at exit.
	Layer *const own = new Layer(std::move(env));
	for (auto &feature : registered())
		own->Add(std::move(feature));
	registered().clear();
	made = own;
	return *own;
}

void read_settings()
{
	auto &outcome = SettingsFiles::Begin("game");
	if (const std::string problem = layer().ReadSettings(); !problem.empty()) {
		outcome.refuse("mira-game.ini", problem);
		LogOverlay(LOG_WARNING, "mira-game.ini keeps its last valid settings: %s\n", problem.c_str());
	}
	idle = layer().Resting();
}

const bool settings_known = is_game() &&
	SettingsFiles::Add("game", [] { return std::vector<std::filesystem::path>{folder() / Layer::SettingsFile}; }, read_settings);

}

bool AddFeature(std::unique_ptr<Feature> feature)
{
	if (is_game())
		registered().push_back(std::move(feature));
	return true;
}

void Frame()
{
	if (!is_game()) {
		idle = true;
		return;
	}
	if (!made)
		read_settings();
	layer().Frame();
	idle = layer().Resting();
	auto &[lock, waiting] = lines();
	std::vector<std::string> now;
	{
		std::lock_guard hold(lock);
		now.swap(waiting);
	}
	for (const auto &line : now)
		LogInfo("%s\n", line.c_str());
}

void Reload()
{
	static const std::string only[] = {"game"};
	if (made)
		SettingsFiles::ReadChanged(only);
}

void RegisterCommand()
{
	if (!is_game())
		return;
	Control::add_command("game", [](const Control::Call &call) {
		if (!made)
			read_settings();
		auto reply = layer().Command(call);
		idle = layer().Resting();
		return reply;
	}, 60000);
	Control::add_feature("game");
}

void Shutdown()
{
	if (Layer *const there = made)
		there->Shutdown();
	idle = true;
}

void Exit()
{
	if (Layer *const there = made)
		there->Exit();
}

}
