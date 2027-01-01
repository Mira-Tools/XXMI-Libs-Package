#pragma once
#include <d3d11_1.h>
#include <atomic>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

// The stage on Direct3D 11: characters dance to MikuMikuDance motions by exchanging the bone tables their draws
// read. HackerContext tells what the game does with its immediate context; everything goes to the real one.
// See qaqr/docs/motion.md.
namespace mira::stage {class Director;struct Reply;}

namespace Mira {
// Whether any of the calls below has work. Off without mira-stage.ini, and the only cost of the stage then.
inline std::atomic<bool> stageOn{false};
inline bool StageOn() {return stageOn.load(std::memory_order_relaxed);}

// Once. `key` turns the name of a key into its virtual key.
void StageStart(const std::filesystem::path &folder,int (*key)(std::string_view),std::function<void(const std::string &)> log);
// Reads mira-stage.ini and the library again.
void StageReload();
// Before Present. `device` creates the buffers the scripts are to recognise, `context` is the real immediate one.
void StageFrame(ID3D11Device *device,ID3D11DeviceContext1 *context,float seconds,bool focused);
// Null before StageStart. What its header marks so is safe from any thread.
mira::stage::Director *Stage();
// A request of a tool, the words after `motion`. Any thread.
mira::stage::Reply StageCommand(std::span<const std::string> words);

// All of these only while StageOn(), and only for the immediate context.
void StageMapped(ID3D11Resource *resource,UINT subresource,D3D11_MAP type,D3D11_MAPPED_SUBRESOURCE *mapped);
void StageUnmapping(ID3D11Resource *resource,UINT subresource);
void StageUpdated(ID3D11Resource *resource,const D3D11_BOX *box,const void *data);
void StageCreated(ID3D11Buffer *buffer,const D3D11_BUFFER_DESC &desc,const D3D11_SUBRESOURCE_DATA *data);
void StageConstants(UINT start,UINT count,ID3D11Buffer *const *buffers,const UINT *first=nullptr);
// Around a dispatch: puts the expressions of a motion into the weights of the shape keys the shader adds up.
void StageDispatch(ID3D11DeviceContext1 *context,uint64_t shader);
void StageDispatched(ID3D11DeviceContext1 *context);
void StageDraw(ID3D11DeviceContext1 *context,UINT count,UINT first,INT base,
               const D3D11_INPUT_ELEMENT_DESC *elements,UINT elementCount,uint64_t layout);
}
