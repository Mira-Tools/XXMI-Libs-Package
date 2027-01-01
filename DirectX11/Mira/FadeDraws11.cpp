#include "FadeDraws11.h"

#include <string>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

#include "../globals.h"
#include "../HackerContext.h"
#include "../ShaderRegex.h"
#include "Camera.h"
#include "FadeShader.h"
#include "OutlineShader.h"

using Microsoft::WRL::ComPtr;

namespace Mira::FadeDraws {

std::atomic<bool> watched = false, active = false;

namespace {

struct Version {
	bool looked = false;
	std::vector<uint8_t> code;            // until a draw needs it
	ComPtr<ID3D11PixelShader> cleared;
};
struct PixelShader {
	Version own;
	ComPtr<ID3D11DeviceChild> patched;    // kept, so that its address stays its own
	Version of_patched;
};

// Guarded by G->mCriticalSection
std::unordered_map<ID3D11DeviceChild*, PixelShader> pixel_shaders;
std::unordered_map<ID3D11DeviceChild*, bool> skinned;
unsigned cleared, left_alone, without, lost;
std::string last_reason;
unsigned told = 0, frames = 0;

// Every shader has to be looked at once, and a crowd brings hundreds of them with the frame the camera starts in. What
// does not fit into this dissolves for a few frames more.
constexpr float LOOK_MS = 2;
float spent_ms = 0; // in this frame

struct LookTime {
	LARGE_INTEGER began, ended, second;
	LookTime() { QueryPerformanceCounter(&began); }
	~LookTime()
	{
		QueryPerformanceCounter(&ended);
		QueryPerformanceFrequency(&second);
		spent_ms += (float)(ended.QuadPart - began.QuadPart) * 1000 / second.QuadPart;
	}
};

bool Load(ID3D11DeviceChild *handle, Dxbc *shader)
{
	auto i = lookup_reloaded_shader(handle);
	if (i != G->mReloadedShaders.end()) {
		const ComPtr<ID3DBlob> code = i->second.byteCode.Unpack();
		if (code && shader->Load(code->GetBufferPointer(), code->GetBufferSize()))
			return true;
	}
	lost++;
	return false;
}

void Look(Version &version, const Dxbc &shader)
{
	version.looked = true;
	const FadeFinding fade = FindNearFade(shader);
	if (fade.kind == FadeFinding::FOUND) {
		version.code = ClearNearFade(shader, fade);
		cleared++;
	} else if (fade.kind == FadeFinding::LEFT) {
		last_reason = fade.why;
		left_alone++;
	} else {
		without++;
	}
}

ID3D11PixelShader *Use(Version &version, ID3D11Device *device)
{
	if (!version.code.empty()) {
		if (FAILED(device->CreatePixelShader(version.code.data(), version.code.size(), nullptr, &version.cleared))) {
			last_reason = "the changed shader is refused";
			cleared--;
			left_alone++;
		}
		version.code = std::vector<uint8_t>();
	}
	return version.cleared.Get();
}

bool IsSkinned(ID3D11VertexShader *handle)
{
	auto i = skinned.find(handle);
	if (i == skinned.end()) {
		if (spent_ms > LOOK_MS)
			return false;
		const LookTime time;
		Dxbc shader;
		i = skinned.emplace(handle, Load(handle, &shader) && IsSkinnedVertexShader(shader)).first;
	}
	return i->second;
}

} // namespace

void OnPresent()
{
	const Camera::Fade wanted = Camera::FadeWanted();
	const bool now = wanted == Camera::Fade::Cleared;
	if (watched != (wanted != Camera::Fade::Game))
		watched = !watched;
	if (active != now) {
		active = now;
		LogInfo("Near fade: characters %s\n", now ? "stay as they are when the camera comes close" : "dissolve near the camera as the game has it");
		frames = 0;
	}
	spent_ms = 0;
	if (!now || ++frames % 120)
		return;

	CriticalSectionGuard(&G->mCriticalSection);
	if (told == cleared + left_alone + without + lost)
		return;
	told = cleared + left_alone + without + lost;
	Camera::ReportFade(cleared, left_alone);
	LogInfo("Near fade: %u shaders of characters draw without it, %u have it and are left as they are%s%s, %u have none\n",
		cleared, left_alone, left_alone ? ", the last one as " : "", left_alone ? last_reason.c_str() : "", without);
	if (lost)
		LogInfo("Near fade: %u shaders were made before the option was on, and are not known. They are after the next start of the game\n", lost);
}

void Patched(ID3D11DeviceChild *original, ID3D11DeviceChild *patched, const void *code, size_t size)
{
	Dxbc shader;
	if (!watched || !shader.Load(code, size) || !shader.IsPixelShader())
		return;
	CriticalSectionGuard(&G->mCriticalSection);
	PixelShader &known = pixel_shaders[original];
	known.patched = patched;
	known.of_patched = Version();
	Look(known.of_patched, shader);
}

void Forget(ID3D11DeviceChild *shader)
{
	CriticalSectionGuard(&G->mCriticalSection);
	pixel_shaders.erase(shader);
	skinned.erase(shader);
}

ID3D11PixelShader *Instead(HackerContext *hacker, ID3D11DeviceContext1 *context, ID3D11Device *device)
{
	ID3D11PixelShader *handle = hacker->mCurrentPixelShaderHandle;
	if (!hacker->mCurrentVertexShaderHandle || !IsSkinned(hacker->mCurrentVertexShaderHandle))
		return nullptr;
	// This very draw may be the one that puts another shader in its place, and that has to last:
	const auto info = lookup_reloaded_shader(handle);
	if (!shader_regex_groups.empty() && info != G->mReloadedShaders.end() && info->second.deferred_replacement_candidate && !info->second.deferred_replacement_processed)
		return nullptr;

	ComPtr<ID3D11PixelShader> bound;
	context->PSGetShader(&bound, nullptr, nullptr);
	PixelShader &known = pixel_shaders[handle];
	if (known.patched && bound.Get() == known.patched.Get())
		return Use(known.of_patched, device);
	if (bound.Get() != handle) {
		// From ShaderFixes, or patched before the option was on
		lost += !known.own.looked;
		known.own.looked = true;
		return nullptr;
	}
	if (!known.own.looked) {
		if (spent_ms > LOOK_MS)
			return nullptr;
		const LookTime time;
		Dxbc shader;
		known.own.looked = true;
		if (Load(handle, &shader))
			Look(known.own, shader);
	}
	return Use(known.own, device);
}

} // namespace Mira::FadeDraws
