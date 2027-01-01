#pragma once

// Reads what the rules in MatchRules.h compare from the game's own buffers: the
// bones its vertices follow and the layout of its shape keys. The copies are
// made once per mesh in question and read when the card is done with them, so
// no frame waits for them.

#include "MatchRules.h"

#include <d3d11_1.h>
#include <functional>
#include <wrl/client.h>

namespace Mira::Match {

// Where a vertex keeps the bones it follows.
struct BlendIndices {
	UINT slot = 0, offset = 0;
	bool wide = false; // 16 bits each
};
// None unless the layout has bone indices along with their weights. Unreal names
// all elements ATTRIBUTE, there it goes by their formats.
std::vector<BlendIndices> blend_indices(const D3D11_INPUT_ELEMENT_DESC *elements, UINT count);

class MeshReader {
public:
	using Bones = std::function<void(uint32_t mesh, std::span<const uint32_t> counts)>;
	using Shape = std::function<void(uint32_t hash, ShapeBatch batch)>;

	// During the draw, on any context. False if there is nothing to read.
	bool bones(uint32_t mesh, std::vector<Segment> segments, ID3D11DeviceContext1 *context, std::span<const BlendIndices> blend, int base_vertex);
	// During the dispatch, which has the shape keys in cb0.
	void shape(uint32_t hash, ID3D11DeviceContext1 *context);

	bool busy() const { return !mesh_jobs.empty() || !shape_jobs.empty(); }
	// Once a frame, on the immediate context.
	void poll(ID3D11DeviceContext1 *context, const Bones &on_bones, const Shape &on_shape);
	void clear() { mesh_jobs.clear(); shape_jobs.clear(); }

private:
	using Buffer = Microsoft::WRL::ComPtr<ID3D11Buffer>;
	struct MeshJob {
		uint32_t mesh = 0;
		std::vector<Segment> segments;
		std::vector<BlendIndices> blend; // all in one slot
		Buffer indices, vertices;        // the game's, then the copies
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		UINT index_offset = 0, vertex_offset = 0, stride = 0;
		int base_vertex = 0;
		bool copied = false;
	};
	struct ShapeJob {
		uint32_t hash = 0;
		Buffer copy;
	};

	static Buffer staging(ID3D11DeviceContext1 *context, UINT bytes);
	static bool copy(MeshJob &job, ID3D11DeviceContext1 *context);
	static std::vector<uint32_t> count(const MeshJob &job, const D3D11_MAPPED_SUBRESOURCE &indices, const D3D11_MAPPED_SUBRESOURCE &vertices);

	std::mutex mutex;
	std::vector<MeshJob> mesh_jobs;
	std::vector<ShapeJob> shape_jobs;
};

}
