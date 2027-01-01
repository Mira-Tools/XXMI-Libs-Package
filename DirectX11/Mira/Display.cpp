#include "Display.h"

#include <fstream>
#include <iterator>

#include "EngineHooks.h"
#include "../globals.h"
#include "DrawFilters.h"
#include "SkeletonCopies.h"
#include "TextureMatches.h"

namespace Mira::Display {

static constexpr wchar_t SETTINGS_FILE[] = L"mira-display.ini";

static DisplaySettings settings;

const std::wstring &RuntimeFolder()
{
	static const std::wstring folder = [] {
		wchar_t path[MAX_PATH];
		std::wstring module_path(path, GetModuleFileNameW(migoto_handle, path, MAX_PATH));
		return module_path.substr(0, module_path.rfind(L'\\') + 1);
	}();
	return folder;
}

static void LoadSettings()
{
	std::ifstream file(RuntimeFolder() + SETTINGS_FILE, std::ios::binary);
	if (!file) {
		settings = DisplaySettings();
		return;
	}

	const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	std::string error;
	if (ParseDisplaySettings(text, &settings, &error))
		LogInfoW(L"Loaded %ls\n", SETTINGS_FILE);
	else
		LogOverlay(LOG_WARNING, "mira-display.ini keeps its last valid settings: %s\n", error.c_str());
}

// Called with every section parsed: features look for what they need among them.
static void OnConfigLoaded()
{
	LoadSettings();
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
	return true;
}();

} // namespace Mira::Display
