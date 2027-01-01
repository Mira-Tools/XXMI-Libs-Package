#include "Display.h"

#include <fstream>
#include <iterator>

#include "EngineHooks.h"
#include "../globals.h"
#include "Control.h"
#include "DrawFilters.h"
#include "SettingsFiles.h"
#include "SkeletonCopies.h"
#include "TextureMatches.h"

namespace Mira::Display {

static constexpr wchar_t SETTINGS_FILE[] = L"mira-display.ini";

static DisplaySettings settings;
static DisplaySettings loaded; // with the scripts

const std::wstring &RuntimeFolder()
{
	static const std::wstring folder = [] {
		wchar_t path[MAX_PATH];
		std::wstring module_path(path, GetModuleFileNameW(migoto_handle, path, MAX_PATH));
		return module_path.substr(0, module_path.rfind(L'\\') + 1);
	}();
	return folder;
}

static SettingsFiles::Outcome &LoadSettings()
{
	SettingsFiles::Outcome &outcome = SettingsFiles::Begin("display");
	std::ifstream file(RuntimeFolder() + SETTINGS_FILE, std::ios::binary);
	if (!file) {
		settings = DisplaySettings();
		return outcome;
	}

	const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	std::string error;
	if (ParseDisplaySettings(text, &settings, &error))
		LogInfoW(L"Loaded %ls\n", SETTINGS_FILE);
	else {
		outcome.refuse("mira-display.ini", error);
		LogOverlay(LOG_WARNING, "mira-display.ini keeps its last valid settings: %s\n", error.c_str());
	}
	return outcome;
}

// Without the scripts. What is found among their sections, and the key they could take, wait for the next load.
static void ReadAgain()
{
	CriticalSectionGuard(&G->mCriticalSection);
	const DisplaySettings before = settings;
	SettingsFiles::Outcome &outcome = LoadSettings();

	outcome.reload = settings.copies != loaded.copies || settings.hud_key != loaded.hud_key;
	// The key may have switched it since:
	if (settings.hud != before.hud)
		DrawFilters::HideInterface(settings.hud);
	DrawFilters::Apply(settings);
	if (settings.mips != before.mips || settings.look != before.look || settings.cache != before.cache || settings.import != before.import)
		TextureMatches::OnConfigLoaded(settings);
}

// Called with every section parsed: features look for what they need among them.
static void OnConfigLoaded()
{
	LoadSettings();
	loaded = settings;
	Control::add_feature("outline_width");
	SkeletonCopies::OnConfigLoaded(settings.copies);
	DrawFilters::OnConfigLoaded(settings);
	TextureMatches::OnConfigLoaded(settings);
}

void OnPresent(HackerDevice *device, HackerContext *context, IDXGISwapChain1 *swap_chain)
{
	SkeletonCopies::OnPresent(device, context);
	DrawFilters::OnPresent(swap_chain);
	TextureMatches::OnPresent();
}

static const bool hooked = [] {
	engine_hooks.config_loaded = OnConfigLoaded;
	return SettingsFiles::Add("display", [] { return std::vector<std::filesystem::path>{RuntimeFolder() + SETTINGS_FILE}; }, ReadAgain);
}();

} // namespace Mira::Display
