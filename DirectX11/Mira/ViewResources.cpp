#include "ViewResources.h"

#include <atomic>
#include <cstdint>
#include <iterator>

namespace Mira::ViewResources {

namespace {

// {6C0D2B5E-3B07-4C55-9F0B-6E0E5D7B3A41}
constexpr GUID WATCH = { 0x6c0d2b5e, 0x3b07, 0x4c55, { 0x9f, 0x0b, 0x6e, 0x0e, 0x5d, 0x7b, 0x3a, 0x41 } };

struct Entry {
	std::atomic<ID3D11ShaderResourceView*> view;
	std::atomic<ID3D11Resource*> resource;
};

constexpr unsigned SETS = 512, WAYS = 2;
Entry entries[SETS][WAYS];
// Views that were asked for once. Many are made for a single frame, and it takes a second time to be worth it:
std::atomic<ID3D11ShaderResourceView*> seen[256];
std::atomic<bool> unsupported; // by the device, which does not keep the object
std::atomic<unsigned> known;
SRWLOCK writing = SRWLOCK_INIT; // and nothing of Direct3D is called with it

size_t place(const void *view)
{
	return size_t(reinterpret_cast<uintptr_t>(view) * 0x9e3779b97f4a7c15 >> 40);
}

void forget(ID3D11ShaderResourceView *view)
{
	AcquireSRWLockExclusive(&writing);
	for (Entry &entry : entries[place(view) % SETS]) {
		if (entry.view.load(std::memory_order_relaxed) == view) {
			entry.view.store(nullptr, std::memory_order_release);
			known--;
		}
	}
	ReleaseSRWLockExclusive(&writing);
}

// Lives as long as the view does, and nobody else has it.
class Watch final : public IUnknown {
	std::atomic<ULONG> references = 1;
	ID3D11ShaderResourceView *view;
public:
	explicit Watch(ID3D11ShaderResourceView *view) : view(view) {}

	STDMETHOD(QueryInterface)(REFIID id, void **out) override
	{
		if (!out)
			return E_POINTER;
		*out = id == __uuidof(IUnknown) ? this : nullptr;
		if (!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHOD_(ULONG, AddRef)() override { return references.fetch_add(1, std::memory_order_relaxed) + 1; }
	STDMETHOD_(ULONG, Release)() override
	{
		const ULONG left = references.fetch_sub(1, std::memory_order_acq_rel) - 1;
		if (!left) {
			forget(view);
			delete this;
		}
		return left;
	}
};

void remember(ID3D11ShaderResourceView *view, ID3D11Resource *resource)
{
	bool room = false;
	for (const Entry &entry : entries[place(view) % SETS])
		room |= !entry.view.load(std::memory_order_relaxed);
	if (!room)
		return;

	Watch *watch = new Watch(view);
	const HRESULT hr = view->SetPrivateDataInterface(WATCH, watch);
	if (!watch->Release() || FAILED(hr)) {
		unsupported.store(true, std::memory_order_relaxed);
		return;
	}

	AcquireSRWLockExclusive(&writing);
	Entry *free = nullptr;
	for (Entry &entry : entries[place(view) % SETS]) {
		const ID3D11ShaderResourceView *other = entry.view.load(std::memory_order_relaxed);
		if (other == view) { // another thread was first
			free = nullptr;
			break;
		}
		if (!other && !free)
			free = &entry;
	}
	if (free) {
		free->resource.store(resource, std::memory_order_relaxed);
		free->view.store(view, std::memory_order_release);
		known++;
	}
	ReleaseSRWLockExclusive(&writing);
}

} // namespace

ID3D11Resource *Of(ID3D11ShaderResourceView *view)
{
	// The entry of a view stays as it is for as long as the view is there:
	for (const Entry &entry : entries[place(view) % SETS]) {
		if (entry.view.load(std::memory_order_acquire) == view)
			return entry.resource.load(std::memory_order_relaxed);
	}

	ID3D11Resource *resource = nullptr;
	view->GetResource(&resource);
	if (resource)
		resource->Release();

	if (resource && !unsupported.load(std::memory_order_relaxed)
			&& seen[place(view) % std::size(seen)].exchange(view, std::memory_order_relaxed) == view)
		remember(view, resource);
	return resource;
}

unsigned Known() { return known; }

} // namespace Mira::ViewResources
