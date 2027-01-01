#include "Camera11.h"
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace Mira::Camera11 {
std::atomic<unsigned> open{0};
namespace {
struct alignas(16) Block {unsigned char bytes[16];};
// The game writes here instead of into the driver's memory, which is slow to
// read back and may lie on the graphics card.
struct Mapping {
	ID3D11Resource *resource{};
	UINT subresource{};
	void *real{};
	size_t bytes{};
	DWORD thread{};
	std::vector<Block> memory;
};
std::mutex lock;
std::vector<std::unique_ptr<Mapping>> mappings;
thread_local std::vector<Block> scratch;
thread_local D3D11_SUBRESOURCE_DATA created;

size_t constants(ID3D11Resource *resource,D3D11_BUFFER_DESC &desc) {
	D3D11_RESOURCE_DIMENSION kind{};
	if (!resource) return 0;
	resource->GetType(&kind);
	if (kind!=D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
	static_cast<ID3D11Buffer *>(resource)->GetDesc(&desc);
	return desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER?desc.ByteWidth:0;
}
}

void Mapped(ID3D11Resource *resource,UINT subresource,D3D11_MAP type,HRESULT hr,D3D11_MAPPED_SUBRESOURCE *mapped) {
	// Any other way of mapping keeps parts of what was there.
	if (type!=D3D11_MAP_WRITE_DISCARD || FAILED(hr) || !mapped || !mapped->pData) return;
	D3D11_BUFFER_DESC desc;
	const size_t bytes=constants(resource,desc);
	if (!bytes || !Camera::Wants(bytes)) return;
	std::lock_guard hold(lock);
	Mapping *m{};
	for (auto &x:mappings) if (!x->resource) m=x.get();
	if (!m) m=mappings.emplace_back(std::make_unique<Mapping>()).get();
	// What the game leaves unwritten must not look like an earlier View.
	m->memory.assign((bytes+15)/16,{});
	m->thread=GetCurrentThreadId();
	m->resource=resource;
	m->subresource=subresource;
	m->real=mapped->pData;
	m->bytes=bytes;
	mapped->pData=m->memory.data();
	open.fetch_add(1,std::memory_order_relaxed);
}

void Unmapping(ID3D11Resource *resource,UINT subresource) {
	Mapping *m{};
	{
		std::lock_guard hold(lock);
		// Two deferred contexts may have the same buffer open, each on its thread.
		for (auto &x:mappings) if (x->resource==resource && x->subresource==subresource && (!m || x->thread==GetCurrentThreadId())) m=x.get();
	}
	if (!m) return;
	Camera::Patch(m->memory.data(),m->bytes);
	std::memcpy(m->real,m->memory.data(),m->bytes);
	open.fetch_sub(1,std::memory_order_relaxed);
	std::lock_guard hold(lock);
	m->resource=nullptr;
}

const void *Updating(ID3D11Resource *resource,UINT subresource,const D3D11_BOX *box,const void *data) {
	D3D11_BUFFER_DESC desc;
	if (subresource || box || !data) return data;
	const size_t bytes=constants(resource,desc);
	if (!bytes || !Camera::Wants(bytes)) return data;
	scratch.resize((bytes+15)/16);
	std::memcpy(scratch.data(),data,bytes);
	return Camera::Patch(scratch.data(),bytes)==Camera::Kind::None?data:scratch.data();
}

const D3D11_SUBRESOURCE_DATA *Creating(const D3D11_BUFFER_DESC *desc,const D3D11_SUBRESOURCE_DATA *data) {
	if (!desc || !data || !data->pSysMem || !(desc->BindFlags&D3D11_BIND_CONSTANT_BUFFER) || !Camera::Wants(desc->ByteWidth)) return data;
	scratch.resize((desc->ByteWidth+15)/16);
	std::memcpy(scratch.data(),data->pSysMem,desc->ByteWidth);
	if (Camera::Patch(scratch.data(),desc->ByteWidth)==Camera::Kind::None) return data;
	created={scratch.data(),data->SysMemPitch,data->SysMemSlicePitch};
	return &created;
}
}
