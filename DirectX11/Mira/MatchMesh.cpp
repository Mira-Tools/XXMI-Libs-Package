#include "MatchMesh.h"

#include <algorithm>

namespace Mira::Match {

namespace {

// The constants of the game's shape key loader: 32 rows of offsets, 32 of
// values, and two that say what to do, as WWMI's ShapeKeyOverrider.hlsl reads them.
constexpr UINT ShapeRows = 66;

// 4 components, or 0 for formats that hold neither bones nor weights.
UINT row_size(DXGI_FORMAT format, bool *integer)
{
	*integer = false;
	switch (format) {
		case DXGI_FORMAT_R8G8B8A8_UINT:
		case DXGI_FORMAT_R8G8B8A8_SINT:
			*integer = true;
			[[fallthrough]];
		case DXGI_FORMAT_R8G8B8A8_UNORM:
			return 4;
		case DXGI_FORMAT_R16G16B16A16_UINT:
		case DXGI_FORMAT_R16G16B16A16_SINT:
			*integer = true;
			[[fallthrough]];
		case DXGI_FORMAT_R16G16B16A16_UNORM:
		case DXGI_FORMAT_R16G16B16A16_FLOAT:
			return 8;
		case DXGI_FORMAT_R32G32B32A32_FLOAT:
			return 16;
		default:
			return 0;
	}
}

UINT element_size(DXGI_FORMAT format)
{
	switch (format) {
		case DXGI_FORMAT_R32G32B32A32_TYPELESS: case DXGI_FORMAT_R32G32B32A32_FLOAT: case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32A32_SINT:
			return 16;
		case DXGI_FORMAT_R32G32B32_TYPELESS: case DXGI_FORMAT_R32G32B32_FLOAT: case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R32G32B32_SINT:
			return 12;
		case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_UINT:
		case DXGI_FORMAT_R16G16B16A16_SNORM: case DXGI_FORMAT_R16G16B16A16_SINT: case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R32G32_SINT:
			return 8;
		case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R16_SNORM: case DXGI_FORMAT_R16_SINT:
		case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R8G8_UINT: case DXGI_FORMAT_R8G8_SNORM: case DXGI_FORMAT_R8G8_SINT:
			return 2;
		case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_UINT: case DXGI_FORMAT_R8_SNORM: case DXGI_FORMAT_R8_SINT:
			return 1;
		default:
			return 4;
	}
}

bool named(const D3D11_INPUT_ELEMENT_DESC &e, const char *name) { return e.SemanticName && !_strnicmp(e.SemanticName, name, strlen(name)); }

}

std::vector<BlendIndices> blend_indices(const D3D11_INPUT_ELEMENT_DESC *elements, UINT count)
{
	std::vector<BlendIndices> out;
	std::array<UINT, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> next{}, weights{}; // the end of a slot so far, and of its weights
	const bool by_name = std::any_of(elements, elements + count, [](const auto &e) { return named(e, "BLENDINDICES"); });
	bool weighted = false;
	for (UINT i = 0; i < count; i++) {
		const D3D11_INPUT_ELEMENT_DESC &e = elements[i];
		if (e.InputSlot >= next.size())
			continue;
		const UINT offset = e.AlignedByteOffset == D3D11_APPEND_ALIGNED_ELEMENT ? next[e.InputSlot] : e.AlignedByteOffset;
		next[e.InputSlot] = offset + element_size(e.Format);
		if (e.InputSlotClass != D3D11_INPUT_PER_VERTEX_DATA)
			continue;
		bool integer;
		const UINT size = row_size(e.Format, &integer);
		if (by_name)
			weighted |= named(e, "BLENDWEIGHT");
		else if (size && !integer)
			weights[e.InputSlot] = std::max(weights[e.InputSlot], offset + size);
		if (size && integer && (!by_name || named(e, "BLENDINDICES")))
			out.push_back({e.InputSlot, offset, size == 8});
	}
	// Weights are next to their bones. Any other integers mean something else:
	if (!by_name)
		std::erase_if(out, [&](const BlendIndices &b) { return weights[b.slot] <= b.offset; });
	else if (!weighted)
		out.clear();
	// More than four bones a vertex share a slot:
	if (!out.empty())
		std::erase_if(out, [slot = out.front().slot](const BlendIndices &b) { return b.slot != slot; });
	return out;
}

bool MeshReader::bones(uint32_t mesh, std::vector<Segment> segments, ID3D11DeviceContext1 *context, std::span<const BlendIndices> blend, int base_vertex)
{
	MeshJob job;
	job.mesh = mesh;
	job.segments = std::move(segments);
	job.blend.assign(blend.begin(), blend.end());
	job.base_vertex = base_vertex;
	if (blend.empty() || job.segments.empty())
		return false;
	context->IAGetIndexBuffer(&job.indices, &job.format, &job.index_offset);
	context->IAGetVertexBuffers(blend.front().slot, 1, &job.vertices, &job.stride, &job.vertex_offset);
	if (!job.indices || !job.vertices || !job.stride || (job.format != DXGI_FORMAT_R16_UINT && job.format != DXGI_FORMAT_R32_UINT))
		return false;
	std::lock_guard lock(mutex);
	mesh_jobs.push_back(std::move(job));
	return true;
}

void MeshReader::shape(uint32_t hash, ID3D11DeviceContext1 *context)
{
	// What a deferred context copies is not there before the game submits it, and nothing would tell:
	if (context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		return;
	Buffer constants;
	UINT first = 0, rows = 0;
	context->CSGetConstantBuffers1(0, 1, &constants, &first, &rows);
	if (!constants)
		return;
	D3D11_BUFFER_DESC desc;
	constants->GetDesc(&desc);
	if (uint64_t(first + ShapeRows) * 16 > desc.ByteWidth)
		return;
	ShapeJob job = {hash, staging(context, ShapeRows * 16)};
	if (!job.copy)
		return;
	// Now, as the game writes the next batch to the same buffer:
	const D3D11_BOX box = {first * 16, 0, 0, (first + ShapeRows) * 16, 1, 1};
	context->CopySubresourceRegion(job.copy.Get(), 0, 0, 0, 0, constants.Get(), 0, &box);
	std::lock_guard lock(mutex);
	shape_jobs.push_back(std::move(job));
}

MeshReader::Buffer MeshReader::staging(ID3D11DeviceContext1 *context, UINT bytes)
{
	Microsoft::WRL::ComPtr<ID3D11Device> device;
	context->GetDevice(&device);
	const D3D11_BUFFER_DESC desc = {bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
	Buffer out;
	device->CreateBuffer(&desc, nullptr, &out);
	return out;
}

bool MeshReader::copy(MeshJob &job, ID3D11DeviceContext1 *context)
{
	for (Buffer *buffer : {std::addressof(job.indices), std::addressof(job.vertices)}) {
		D3D11_BUFFER_DESC desc;
		(*buffer)->GetDesc(&desc);
		Buffer to = staging(context, desc.ByteWidth);
		if (!to)
			return false;
		context->CopySubresourceRegion(to.Get(), 0, 0, 0, 0, buffer->Get(), 0, nullptr);
		*buffer = std::move(to);
	}
	return job.copied = true;
}

// The skeleton of a segment ends with the last bone any of its vertices follows.
std::vector<uint32_t> MeshReader::count(const MeshJob &job, const D3D11_MAPPED_SUBRESOURCE &indices, const D3D11_MAPPED_SUBRESOURCE &vertices)
{
	const bool wide = job.format == DXGI_FORMAT_R32_UINT;
	const uint64_t size = wide ? 4 : 2;
	std::vector<uint32_t> out;
	UINT row = 0; // bytes of a vertex that are read
	for (const BlendIndices &b : job.blend)
		row = std::max(row, b.offset + (b.wide ? 8 : 4));
	for (const Segment &segment : job.segments) {
		if (job.index_offset + segment.end() * size > indices.RowPitch)
			return {};
		const uint8_t *from = static_cast<const uint8_t*>(indices.pData) + job.index_offset + segment.first * size;
		uint32_t last = 0;
		for (uint32_t i = 0; i < segment.count; i++) {
			const int64_t vertex = int64_t(job.base_vertex) + (wide ? reinterpret_cast<const uint32_t*>(from)[i] : reinterpret_cast<const uint16_t*>(from)[i]);
			const int64_t at = job.vertex_offset + vertex * job.stride;
			if (vertex < 0 || at + row > vertices.RowPitch)
				return {};
			for (const BlendIndices &b : job.blend) {
				const uint8_t *bones = static_cast<const uint8_t*>(vertices.pData) + at + b.offset;
				for (int n = 0; n < 4; n++)
					last = std::max<uint32_t>(last, b.wide ? reinterpret_cast<const uint16_t*>(bones)[n] : bones[n]);
			}
		}
		out.push_back(last + 1);
	}
	return out;
}

void MeshReader::clear()
{
	std::lock_guard lock(mutex);
	mesh_jobs.clear();
	shape_jobs.clear();
}

void MeshReader::poll(ID3D11DeviceContext1 *context, const Bones &on_bones, const Shape &on_shape)
{
	std::lock_guard lock(mutex);
	D3D11_MAPPED_SUBRESOURCE indices, vertices;

	// One mesh a frame: a million indices take about a millisecond.
	if (!mesh_jobs.empty()) {
		MeshJob &job = mesh_jobs.front();
		std::vector<uint32_t> counts;
		bool done = true;
		if (!job.copied) {
			done = !copy(job, context);
		} else if (const HRESULT hr = context->Map(job.vertices.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &vertices); SUCCEEDED(hr)) {
			// Copied first, so it is there as well
			if (SUCCEEDED(context->Map(job.indices.Get(), 0, D3D11_MAP_READ, 0, &indices))) {
				// Buffers have no rows, not every driver says how long they are:
				D3D11_BUFFER_DESC desc;
				job.indices->GetDesc(&desc);
				indices.RowPitch = desc.ByteWidth;
				job.vertices->GetDesc(&desc);
				vertices.RowPitch = desc.ByteWidth;
				counts = count(job, indices, vertices);
				context->Unmap(job.indices.Get(), 0);
			}
			context->Unmap(job.vertices.Get(), 0);
		} else {
			done = hr != DXGI_ERROR_WAS_STILL_DRAWING;
		}
		if (done) {
			on_bones(job.mesh, counts);
			mesh_jobs.erase(mesh_jobs.begin());
		}
	}

	std::erase_if(shape_jobs, [&](ShapeJob &job) {
		D3D11_MAPPED_SUBRESOURCE mapped;
		const HRESULT hr = context->Map(job.copy.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if (FAILED(hr))
			return hr != DXGI_ERROR_WAS_STILL_DRAWING;
		const uint32_t *row = static_cast<const uint32_t*>(mapped.pData);
		const ShapeBatch batch = {row[0] + row[1] + row[2] + row[3], row[65 * 4 + 1]};
		context->Unmap(job.copy.Get(), 0);
		on_shape(job.hash, batch);
		return true;
	});
}

}
