#pragma once
#include <d3d11.h>
#include <algorithm>
#include <cstdint>
#include <vector>

// Where the vertices of a skinned draw keep what the stage reads of them, from the description of its input. The
// other graphics APIs of this game have the same one translated.
namespace Mira {
struct StageVertices {
    bool usable{};
    UINT positionSlot{},positionOffset{},skinSlot{};
    std::vector<uint32_t> bones,weights; // offsets of four of each
    bool wideBones{};
};
inline StageVertices stage_vertices(const D3D11_INPUT_ELEMENT_DESC *elements,UINT count) {
    StageVertices l;
    // Unreal names every input ATTRIBUTE and numbers them: 0 the position, then four bones and their weights.
    const D3D11_INPUT_ELEMENT_DESC *position{};
    for (UINT i=0;i<count;++i) {
        const auto &e=elements[i];
        if (e.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA || e.Format!=DXGI_FORMAT_R32G32B32_FLOAT || !e.SemanticName) continue;
        const bool named=!_stricmp(e.SemanticName,"POSITION") || !_stricmp(e.SemanticName,"ATTRIBUTE");
        if (named && e.SemanticIndex==0) position=&e;
    }
    if (!position) return l;
    std::vector<uint32_t> offsets[2];
    UINT slot=~0u;
    for (UINT i=0;i<count;++i) {
        const auto &e=elements[i];
        const bool wide=e.Format==DXGI_FORMAT_R16G16B16A16_UINT;
        if (e.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA || (e.Format!=DXGI_FORMAT_R8G8B8A8_UINT && !wide)) continue;
        if (slot==~0u) {slot=e.InputSlot;l.wideBones=wide;}
        if (e.InputSlot==slot && wide==l.wideBones) offsets[0].push_back(e.AlignedByteOffset);
    }
    for (UINT i=0;i<count;++i) if (elements[i].InputSlot==slot && elements[i].Format==DXGI_FORMAT_R8G8B8A8_UNORM) offsets[1].push_back(elements[i].AlignedByteOffset);
    for (auto &list:offsets) std::sort(list.begin(),list.end());
    const size_t groups=std::min(offsets[0].size(),offsets[1].size());
    if (!groups || groups>2 || std::find(offsets[0].begin(),offsets[0].end(),D3D11_APPEND_ALIGNED_ELEMENT)!=offsets[0].end()) return l;
    for (auto &list:offsets) list.resize(groups);
    l.usable=true;
    l.positionSlot=position->InputSlot;
    l.positionOffset=position->AlignedByteOffset==D3D11_APPEND_ALIGNED_ELEMENT?0:position->AlignedByteOffset;
    l.skinSlot=slot;
    l.bones=std::move(offsets[0]);
    l.weights=std::move(offsets[1]);
    return l;
}
}
