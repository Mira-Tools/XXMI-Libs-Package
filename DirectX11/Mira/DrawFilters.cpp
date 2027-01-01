#include "DrawFilters.h"

#include <string>
#include <unordered_map>
#include <wrl/client.h>

#include "../globals.h"
#include "../HackerContext.h"
#include "../HackerDevice.h"
#include "../input.h"
#include "UidShader.h"

using Microsoft::WRL::ComPtr;

namespace Mira::DrawFilters {

std::atomic<bool> active = false;

namespace {

struct PixelShader {
	bool text = false;
	ComPtr<ID3D11PixelShader> cut; // the text without the UID, for a back buffer of
	UINT cut_width = 0, cut_height = 0;
};

// Everything below is guarded by G->mCriticalSection, which the shaders' code is too
bool hide_uid;
std::unordered_map<ID3D11PixelShader*, PixelShader> pixel_shaders;
UINT back_buffer_width, back_buffer_height;

std::atomic<bool> hud_hidden = false;
std::atomic<ID3D11Resource*> back_buffer = nullptr; // only compared with

void UpdateActive()
{
	active = hide_uid || hud_hidden;
}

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
	return i != G->mReloadedShaders.end() && i->second.byteCode
		&& shader->Load(i->second.byteCode->GetBufferPointer(), i->second.byteCode->GetBufferSize());
}

PixelShader &Find(ID3D11PixelShader *handle)
{
	auto [i, added] = pixel_shaders.try_emplace(handle);
	PixelShader &found = i->second;
	Dxbc shader;
	if (!added || !LoadShader(handle, &shader))
		return found;

	found.text = IsTextShader(shader);
	return found;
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

void OnConfigLoaded(const DisplaySettings &settings)
{
	HideInterface(settings.hud);

	CriticalSectionGuard(&G->mCriticalSection);
	hide_uid = settings.uid;
	UpdateActive();
	// Each was looked at for the options of its time
	pixel_shaders.clear();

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
}

bool BeforeDraw(HackerContext *hacker, Replaced *replaced)
{
	ID3D11DeviceContext1 *context = hacker->GetPassThroughOrigContext1();
	if (hud_hidden && IsInterface(context))
		return false;

	ID3D11PixelShader *handle = hacker->mCurrentPixelShaderHandle;
	if (!handle)
		return true;

	CriticalSectionGuard(&G->mCriticalSection);
	if (!hide_uid)
		return true;
	ID3D11Device *device = hacker->GetHackerDevice()->GetPassThroughOrigDevice1();
	PixelShader &shader = Find(handle);
	if (shader.text) {
		if (ID3D11PixelShader *cut = CutUid(shader, handle, device)) {
			context->PSGetShader(&replaced->pixel_shader, nullptr, nullptr);
			context->PSSetShader(cut, nullptr, 0);
		}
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
	*replaced = Replaced();
}

} // namespace Mira::DrawFilters
