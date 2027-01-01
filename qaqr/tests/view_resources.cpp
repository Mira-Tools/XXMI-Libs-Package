// Which resource a view has, against Direct3D itself, while views come and go at the same addresses.
#include <windows.h>
#include <iostream>
#include <map>
#include <random>
#include <thread>
#include <vector>
#include <wrl/client.h>
#include "../../DirectX11/Mira/ViewResources.cpp"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")

using Microsoft::WRL::ComPtr;
namespace Views = Mira::ViewResources;

static std::atomic<int> failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << std::endl;
		failures++;
	}
}

static ComPtr<ID3D11ShaderResourceView> make(ID3D11Device *device)
{
	const D3D11_BUFFER_DESC desc = { 64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	ComPtr<ID3D11Buffer> buffer;
	device->CreateBuffer(&desc, nullptr, &buffer);
	D3D11_SHADER_RESOURCE_VIEW_DESC as = {};
	as.Format = DXGI_FORMAT_R32_FLOAT;
	as.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	as.Buffer.NumElements = 16;
	ComPtr<ID3D11ShaderResourceView> view;
	device->CreateShaderResourceView(buffer.Get(), &as, &view);
	return view;
}

static bool right(ID3D11ShaderResourceView *view)
{
	ComPtr<ID3D11Resource> resource;
	view->GetResource(&resource);
	return Views::Of(view) == resource.Get() && Views::Of(view) == resource.Get() && Views::Of(view) == resource.Get();
}

// One that does not keep what it is given, as the one of another back end:
struct Forgetful final : ID3D11ShaderResourceView {
	ID3D11Resource *resource = reinterpret_cast<ID3D11Resource*>(this + 1);
	int asked = 0, given = 0;
	STDMETHOD(QueryInterface)(REFIID, void**) override { return E_NOINTERFACE; }
	STDMETHOD_(ULONG, AddRef)() override { return 1; }
	STDMETHOD_(ULONG, Release)() override { return 1; }
	STDMETHOD_(void, GetDevice)(ID3D11Device**) override {}
	STDMETHOD(GetPrivateData)(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
	STDMETHOD(SetPrivateData)(REFGUID, UINT, const void*) override { return S_OK; }
	STDMETHOD(SetPrivateDataInterface)(REFGUID, const IUnknown*) override { given++; return S_OK; }
	STDMETHOD_(void, GetResource)(ID3D11Resource **out) override { asked++; *out = resource; }
	STDMETHOD_(void, GetDesc)(D3D11_SHADER_RESOURCE_VIEW_DESC*) override {}
};
struct FakeResource final : ID3D11Resource {
	STDMETHOD(QueryInterface)(REFIID, void**) override { return E_NOINTERFACE; }
	STDMETHOD_(ULONG, AddRef)() override { return 1; }
	STDMETHOD_(ULONG, Release)() override { return 1; }
	STDMETHOD_(void, GetDevice)(ID3D11Device**) override {}
	STDMETHOD(GetPrivateData)(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
	STDMETHOD(SetPrivateData)(REFGUID, UINT, const void*) override { return S_OK; }
	STDMETHOD(SetPrivateDataInterface)(REFGUID, const IUnknown*) override { return S_OK; }
	STDMETHOD_(void, GetType)(D3D11_RESOURCE_DIMENSION*) override {}
	STDMETHOD_(void, SetEvictionPriority)(UINT) override {}
	STDMETHOD_(UINT, GetEvictionPriority)() override { return 0; }
};

int main()
{
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)))
		return 1;

	{
		ComPtr<ID3D11ShaderResourceView> view = make(device.Get());
		const ULONG references = view.Get()->AddRef();
		Views::Of(view.Get());
		check(!Views::Known(), "one asked for once is not kept");
		check(right(view.Get()) && Views::Known() == 1, "one asked for again is");
		check(view.Get()->AddRef() == references + 1, "without a reference on it");
		view.Get()->Release();
		view.Get()->Release();
	}
	context->Flush();
	check(!Views::Known(), "and goes with it");

	// Views that come and go, so that addresses are used again. Releasing one that is bound keeps it alive a while longer:
	std::mt19937 random(11);
	std::vector<ComPtr<ID3D11ShaderResourceView>> views(1500);
	std::map<ID3D11ShaderResourceView*, int> addresses;
	size_t again = 0, wrong = 0;
	for (int i = 0; i < 60000; i++) {
		auto &view = views[random() % views.size()];
		if (!view || random() % 4 == 0) {
			if (view && random() % 8 == 0)
				context->PSSetShaderResources(random() % 8, 1, view.GetAddressOf());
			view.Reset();
			if (random() % 64 == 0)
				context->Flush();
			view = make(device.Get());
			again += addresses[view.Get()]++ > 0;
		}
		wrong += !right(view.Get());
		// What is bound may only be held by the context by now:
		ComPtr<ID3D11ShaderResourceView> bound;
		context->PSGetShaderResources(random() % 8, 1, &bound);
		wrong += bound && !right(bound.Get());
	}
	check(!wrong, "the resource is always the one Direct3D says");
	check(again > 100, "addresses were used again");
	check(Views::Known() > 700 && Views::Known() <= 1024, "most of them are known");

	// From several threads at once:
	std::vector<std::thread> threads;
	std::atomic<int> bad = 0;
	for (int t = 0; t < 4; t++) {
		threads.emplace_back([&, t] {
			std::mt19937 random(t);
			std::vector<ComPtr<ID3D11ShaderResourceView>> own(40);
			for (int i = 0; i < 20000; i++) {
				auto &view = own[random() % own.size()];
				if (!view || random() % 4 == 0)
					view = make(device.Get());
				bad += !right(view.Get());
				bad += !right(views[random() % 64].Get());
			}
		});
	}
	for (std::thread &thread : threads)
		thread.join();
	check(!bad, "from any thread");

	views.clear();
	context->ClearState();
	context->Flush();
	check(!Views::Known(), "nothing is left of them");

	FakeResource resource;
	Forgetful view;
	view.resource = &resource;
	for (int i = 0; i < 10; i++)
		check(Views::Of(&view) == &resource, "a device that keeps nothing is asked each time");
	check(view.asked == 10 && view.given == 1 && !Views::Known(), "and is not given anything again");

	if (failures)
		return 1;
	std::cout << "view resources: all checks passed\n";
	return 0;
}
