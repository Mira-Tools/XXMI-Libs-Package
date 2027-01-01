#include "DrawFilters.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <wrl/client.h>

#include "../globals.h"
#include "../HackerContext.h"
#include "../HackerDevice.h"
#include "../input.h"
#include "FadeDraws11.h"
#include "LampShader.h"
#include "OutlineShader.h"
#include "UidShader.h"

using Microsoft::WRL::ComPtr;

namespace Mira::DrawFilters {

std::atomic<bool> active = false;

namespace {

struct PixelShader {
	bool text = false;
	bool outline = false;
	ComPtr<ID3D11PixelShader> cut; // the text without the UID, for a back buffer of
	UINT cut_width = 0, cut_height = 0;
	LampShader lamp = LampShader::NONE;
	ComPtr<ID3D11PixelShader> lit; // the lamp that lights characters too
};

struct VertexShader {
	bool skinned = false;
	ComPtr<ID3D11VertexShader> scaled; // the outline at outline_width
};

struct Rasterizer {
	ComPtr<ID3D11RasterizerState> original; // kept, so that its address stays its own
	ComPtr<ID3D11RasterizerState> away[2];  // biased to smaller and to larger depths
};

// Everything below is guarded by G->mCriticalSection, which the shaders' code is too
bool hide_uid, light_characters;
float outline_width = 1; // times the game's own. 0 lays it on the mesh, 1 leaves it alone
float character_brightness;
std::unordered_map<ID3D11PixelShader*, PixelShader> pixel_shaders;
std::unordered_map<ID3D11VertexShader*, VertexShader> vertex_shaders;
std::unordered_map<ID3D11RasterizerState*, Rasterizer> rasterizers;
UINT back_buffer_width, back_buffer_height;

std::atomic<bool> hud_hidden = false;
std::atomic<ID3D11Resource*> back_buffer = nullptr; // only compared with

void UpdateActive()
{
	active = hide_uid || outline_width != 1 || light_characters || hud_hidden || FadeDraws::active;
}

// Vertices or indices of a draw that covers the screen, at most:
constexpr UINT FULL_SCREEN = 6;

// ---------------------------------------------------- The interface ----------------------------------------------------

class HudKey : public InputListener {
	void DownEvent(HackerDevice *device) override { HideInterface(!hud_hidden); }
};
class HudReturnKey : public InputListener {
	void DownEvent(HackerDevice *device) override { HideInterface(false); }
};

// The finished picture reaches the back buffer by an opaque draw, and the interface is blended over it after that.
bool IsInterface(ID3D11DeviceContext1 *context)
{
	ComPtr<ID3D11RenderTargetView> view;
	ComPtr<ID3D11Resource> target;
	ComPtr<ID3D11BlendState> blend;
	D3D11_BLEND_DESC desc;
	FLOAT factor[4];
	UINT samples;

	context->OMGetRenderTargets(1, &view, nullptr);
	if (!view)
		return false;
	view->GetResource(&target);
	if (target.Get() != back_buffer)
		return false;
	context->OMGetBlendState(&blend, factor, &samples);
	if (!blend)
		return false;
	blend->GetDesc(&desc);
	return desc.RenderTarget[0].BlendEnable;
}

// ------------------------------------------------------- Shaders -------------------------------------------------------

// The game's shaders are kept from their creation, see ProcessShaderNotFoundInShaderFixes
bool LoadShader(ID3D11DeviceChild *handle, Dxbc *shader)
{
	auto i = lookup_reloaded_shader(handle);
	if (i == G->mReloadedShaders.end())
		return false;
	const ComPtr<ID3DBlob> code = i->second.byteCode.Unpack();
	return code && shader->Load(code->GetBufferPointer(), code->GetBufferSize());
}

// On characters lamps are as bright as on the scenery at 1, and the game's own sun is near 0.3 of that. What wwmi-dx12
// found to look right is the 1 of the setting:
constexpr float CHARACTER_LIGHT = 0.3334f;

PixelShader &Find(ID3D11PixelShader *handle, ID3D11Device *device)
{
	auto [i, added] = pixel_shaders.try_emplace(handle);
	PixelShader &found = i->second;
	Dxbc shader;
	if (!added || !LoadShader(handle, &shader))
		return found;

	if (hide_uid && IsTextShader(shader)) {
		found.text = true;
	} else if (outline_width != 1 && IsOutlinePixelShader(shader)) {
		found.outline = true;
	} else if (light_characters) {
		const LampFinding lamp = FindLamp(shader);
		if (lamp.kind == LampShader::NONE)
			return found;
		std::string why = "the changed shader is refused";
		const std::vector<uint8_t> code = LightCharacters(shader, lamp, character_brightness * CHARACTER_LIGHT, &why);
		if (!code.empty() && SUCCEEDED(device->CreatePixelShader(code.data(), code.size(), nullptr, &found.lit)))
			found.lamp = lamp.kind;
		const char *name = lamp.kind == LampShader::MANY ? "the small lamps" : "a single lamp";
		if (found.lit)
			LogInfo("Lights: %s of the scenery light characters too\n", name);
		else
			LogInfo("Lights: %s cannot light characters: %s\n", name, why.c_str());
	}
	return found;
}

VertexShader &Find(ID3D11VertexShader *handle, ID3D11Device *device)
{
	auto [i, added] = vertex_shaders.try_emplace(handle);
	Dxbc shader;
	if (!added || !LoadShader(handle, &shader) || !IsSkinnedVertexShader(shader))
		return i->second;

	std::string why;
	const std::vector<uint8_t> code = ScaleOutline(shader, outline_width, &why);
	i->second.skinned = true;
	if (!code.empty() && FAILED(device->CreateVertexShader(code.data(), code.size(), nullptr, &i->second.scaled)))
		why = "the changed shader is refused";
	if (!i->second.scaled)
		LogInfo("Outlines: draws %s, as their vertex shader cannot be changed: %s\n", outline_width ? "keep their width" : "are left out", why.c_str());
	else if (outline_width)
		LogInfo("Outlines: a vertex shader draws them at %.0f%% now\n", outline_width * 100);
	else
		LogInfo("Outlines: a vertex shader lays them on the mesh now\n");
	return i->second;
}

ID3D11PixelShader *CutUid(PixelShader &shader, ID3D11PixelShader *handle, ID3D11Device *device)
{
	if (!back_buffer_width || (shader.cut_width == back_buffer_width && shader.cut_height == back_buffer_height))
		return shader.cut.Get();

	Dxbc dxbc;
	std::string why = "it is not kept";
	std::vector<uint8_t> code;
	if (LoadShader(handle, &dxbc))
		code = CutText(dxbc, UidCuts(back_buffer_width, back_buffer_height), &why);
	shader.cut.Reset();
	shader.cut_width = back_buffer_width;
	shader.cut_height = back_buffer_height;
	if (!code.empty() && FAILED(device->CreatePixelShader(code.data(), code.size(), nullptr, &shader.cut)))
		why = "the changed shader is refused";
	if (shader.cut)
		LogInfo("Hide UID: the interface's text is cut for %ux%u\n", back_buffer_width, back_buffer_height);
	else
		LogInfo("Hide UID: the interface's text cannot be cut: %s\n", why.c_str());
	return shader.cut.Get();
}

// ------------------------------------------------------- Outlines -------------------------------------------------------

// Enough for the shell's back faces to lose where they meet the front faces at a silhouette, and far less than a
// centimetre of cloth, so that a back face nothing covers is still seen.
constexpr INT SHELL_DEPTH_BIAS = 16;
constexpr FLOAT SHELL_SLOPE_BIAS = 2.0f;

ID3D11RasterizerState *AwayFromCamera(ID3D11DeviceContext1 *context, ID3D11Device *device, ID3D11RasterizerState *original)
{
	ComPtr<ID3D11DepthStencilState> depth;
	D3D11_DEPTH_STENCIL_DESC depth_desc = {};
	UINT stencil;
	context->OMGetDepthStencilState(&depth, &stencil);
	if (depth)
		depth->GetDesc(&depth_desc);
	else
		depth_desc = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS};

	bool larger;
	if (depth_desc.DepthEnable && (depth_desc.DepthFunc == D3D11_COMPARISON_LESS || depth_desc.DepthFunc == D3D11_COMPARISON_LESS_EQUAL))
		larger = true;
	else if (depth_desc.DepthEnable && (depth_desc.DepthFunc == D3D11_COMPARISON_GREATER || depth_desc.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL))
		larger = false;
	else
		return nullptr;

	Rasterizer &r = rasterizers[original];
	r.original = original;
	ComPtr<ID3D11RasterizerState> &state = r.away[larger];
	if (!state) {
		D3D11_RASTERIZER_DESC desc = {D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, 0, 0, 0, TRUE};
		if (original)
			original->GetDesc(&desc);
		desc.DepthBias += larger ? SHELL_DEPTH_BIAS : -SHELL_DEPTH_BIAS;
		desc.SlopeScaledDepthBias += larger ? SHELL_SLOPE_BIAS : -SHELL_SLOPE_BIAS;
		device->CreateRasterizerState(&desc, &state);
	}
	return state.Get();
}

// False: the draw has to be left out.
bool ReplaceOutline(HackerContext *hacker, ID3D11DeviceContext1 *context, ID3D11Device *device, Replaced *replaced)
{
	const VertexShader &vertex = Find(hacker->mCurrentVertexShaderHandle, device);
	if (!vertex.skinned)
		return true;
	if (!vertex.scaled)
		return outline_width != 0;

	context->VSGetShader(&replaced->vertex_shader, nullptr, nullptr);
	context->VSSetShader(vertex.scaled.Get(), nullptr, 0);
	// Off the mesh there is nothing that the shell could flicker with:
	if (outline_width)
		return true;
	context->RSGetState(&replaced->rasterizer);
	if (ID3D11RasterizerState *away = AwayFromCamera(context, device, replaced->rasterizer)) {
		context->RSSetState(away);
		replaced->rasterizer_replaced = true;
	}
	return true;
}

} // namespace

bool InterfaceHidden()
{
	return hud_hidden;
}

void HideInterface(bool hide)
{
	CriticalSectionGuard(&G->mCriticalSection);
	if (hud_hidden != hide)
		LogInfo("Interface %s\n", hide ? "hidden" : "shown");
	hud_hidden = hide;
	UpdateActive();
}

void Apply(const DisplaySettings &settings)
{
	CriticalSectionGuard(&G->mCriticalSection);
	const float width = settings.outlines ? 0 : settings.outline_width / 100;
	const bool other_shaders = hide_uid != settings.uid || (outline_width == 1) != (width == 1) || light_characters != settings.character_lights;
	const bool other_light = character_brightness != settings.character_brightness, other_width = outline_width != width;

	hide_uid = settings.uid;
	outline_width = width;
	light_characters = settings.character_lights;
	character_brightness = settings.character_brightness;
	UpdateActive();
	// Each was looked at for the options of its time. The brightness is only written into the lamps and the width into
	// what outlines are drawn with, of which there are few, while to look at all shaders again takes too long for a slider.
	if (other_shaders) {
		pixel_shaders.clear();
		rasterizers.clear();
	} else if (other_light) {
		std::erase_if(pixel_shaders, [](const auto &shader) { return shader.second.lamp != LampShader::NONE; });
	}
	if (other_shaders || other_width)
		vertex_shaders.clear();
}

void OnConfigLoaded(const DisplaySettings &settings)
{
	HideInterface(settings.hud);
	Apply(settings);

	CriticalSectionGuard(&G->mCriticalSection);
	pixel_shaders.clear();
	vertex_shaders.clear();
	rasterizers.clear();

	if (!settings.hud_key.empty()) {
		std::wstring key(settings.hud_key.begin(), settings.hud_key.end());
		if (key.find(L' ') == std::wstring::npos)
			key.insert(0, L"no_modifiers ");
		RegisterKeyBinding(L"hud_key", key.c_str(), std::make_shared<HudKey>(), 0, 0, 0);
		RegisterKeyBinding(L"hud_key", L"VK_ESCAPE", std::make_shared<HudReturnKey>(), 0, 0, 0);
	}
}

void OnPresent(IDXGISwapChain1 *swap_chain)
{
	const bool faded = FadeDraws::active;
	FadeDraws::OnPresent();
	if (faded != FadeDraws::active) {
		CriticalSectionGuard(&G->mCriticalSection);
		UpdateActive();
	}
	if (!active)
		return;

	ComPtr<ID3D11Texture2D> buffer;
	D3D11_TEXTURE2D_DESC desc;
	if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&buffer))))
		return;
	buffer->GetDesc(&desc);
	back_buffer = buffer.Get();

	CriticalSectionGuard(&G->mCriticalSection);
	back_buffer_width = desc.Width;
	back_buffer_height = desc.Height;
}

void Forget(ID3D11DeviceChild *shader)
{
	CriticalSectionGuard(&G->mCriticalSection);
	pixel_shaders.erase(static_cast<ID3D11PixelShader*>(shader));
	vertex_shaders.erase(static_cast<ID3D11VertexShader*>(shader));
	FadeDraws::Forget(shader);
}

bool BeforeDraw(HackerContext *hacker, const DrawCallInfo &call, Replaced *replaced)
{
	ID3D11DeviceContext1 *context = hacker->GetPassThroughOrigContext1();
	if (hud_hidden && IsInterface(context))
		return false;

	ID3D11PixelShader *handle = hacker->mCurrentPixelShaderHandle;
	if (!handle)
		return true;

	CriticalSectionGuard(&G->mCriticalSection);
	ID3D11Device *device = hacker->GetHackerDevice()->GetPassThroughOrigDevice1();
	ID3D11PixelShader *instead = nullptr;
	if (hide_uid || outline_width != 1 || light_characters) {
		PixelShader &shader = Find(handle, device);
		if (shader.outline && hacker->mCurrentVertexShaderHandle) {
			if (!ReplaceOutline(hacker, context, device, replaced))
				return false;
		} else if (shader.text)
			instead = CutUid(shader, handle, device);
		// The sun has the shader of a single lamp and covers the screen. It is not meant for characters:
		else if (shader.lamp == LampShader::MANY || (shader.lamp == LampShader::ONE && std::max(call.IndexCount, call.VertexCount) > FULL_SCREEN))
			instead = shader.lit.Get();
	}
	if (!instead && FadeDraws::active)
		instead = FadeDraws::Instead(hacker, context, device);
	if (instead) {
		context->PSGetShader(&replaced->pixel_shader, nullptr, nullptr);
		context->PSSetShader(instead, nullptr, 0);
	}
	return true;
}

void AfterDraw(HackerContext *hacker, Replaced *replaced)
{
	ID3D11DeviceContext1 *context = hacker->GetPassThroughOrigContext1();
	if (replaced->pixel_shader) {
		context->PSSetShader(replaced->pixel_shader, nullptr, 0);
		replaced->pixel_shader->Release();
	}
	if (replaced->vertex_shader) {
		context->VSSetShader(replaced->vertex_shader, nullptr, 0);
		replaced->vertex_shader->Release();
	}
	if (replaced->rasterizer_replaced)
		context->RSSetState(replaced->rasterizer);
	if (replaced->rasterizer)
		replaced->rasterizer->Release();
	*replaced = Replaced();
}

} // namespace Mira::DrawFilters
