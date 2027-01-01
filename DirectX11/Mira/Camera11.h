#pragma once
#include "Camera.h"
#include <d3d11.h>

// Where the runtime's Direct3D 11 hooks hand their constants to the camera.
// Each call site is one line and costs one test of a bool while it is idle.
namespace Mira::Camera11 {
void Mapped(ID3D11Resource *resource,UINT subresource,D3D11_MAP type,HRESULT hr,D3D11_MAPPED_SUBRESOURCE *mapped);
void Unmapping(ID3D11Resource *resource,UINT subresource);
const void *Updating(ID3D11Resource *resource,UINT subresource,const D3D11_BOX *box,const void *data);
const D3D11_SUBRESOURCE_DATA *Creating(const D3D11_BUFFER_DESC *desc,const D3D11_SUBRESOURCE_DATA *data);

// After the game got the mapped memory.
inline void AfterMap(ID3D11Resource *resource,UINT subresource,D3D11_MAP type,HRESULT hr,D3D11_MAPPED_SUBRESOURCE *mapped) {
	if (Camera::Watching()) Mapped(resource,subresource,type,hr,mapped);
}
// Before anything else looks at what the game wrote.
extern std::atomic<unsigned> open;
inline void BeforeUnmap(ID3D11Resource *resource,UINT subresource) {
	if (open.load(std::memory_order_relaxed)) Unmapping(resource,subresource);
}
// The data to hand on instead, valid until the next call on this thread.
inline const void *Update(ID3D11Resource *resource,UINT subresource,const D3D11_BOX *box,const void *data) {
	return Camera::Watching()?Updating(resource,subresource,box,data):data;
}
inline const D3D11_SUBRESOURCE_DATA *Create(const D3D11_BUFFER_DESC *desc,const D3D11_SUBRESOURCE_DATA *data) {
	return Camera::Watching()?Creating(desc,data):data;
}
}
