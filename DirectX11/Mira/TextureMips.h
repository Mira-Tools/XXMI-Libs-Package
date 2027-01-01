#pragma once

// Makes the smaller levels of a block-compressed texture on the card, from its
// first one alone, and compresses them again. A compute shader averages the
// texels of the first level in linear light, encodes up to four levels at
// once, and hands the averages on for the levels below those, so that no level
// is made from one that was compressed before. A few million texels go at a
// time, and how close the result came is read back without waiting.
//
// Runs on the thread that has the immediate context, except for the compiler.
// The state of the context is as it was after every call.

#include <d3d11_1.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace Mira {

class TextureMips {
	template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

public:
	// How many levels a texture can have by this, 1 for one that is left
	// alone. Each is exactly half of the one before, so a side that cannot be
	// halved any more ends them:
	static UINT Levels(ID3D11Device *device, DXGI_FORMAT format, UINT width, UINT height);

	struct Job {
		// `to` starts at this level of `from`. With 0 it gets a copy of it:
		ComPtr<ID3D11Texture2D> from, to;
		UINT level = 0;

		bool done = false; // Everything is with the card
		// Once it is, and the answer is there: how close what was encoded is
		// to the averages, in decibels, for color and for alpha. Only blocks
		// with any detail count, as a texture can be mostly empty:
		double color = 0, alpha = 0;

	private:
		friend class TextureMips;
		D3D11_TEXTURE2D_DESC desc{};
		UINT levels = 0, base = 0, x = 0, y = 0;
		unsigned generation = 0;
		ComPtr<ID3D11ShaderResourceView> view;
		ComPtr<ID3D11Buffer> answer;
	};

	enum class Answer { Pending, There, Failed };

	// Whether the shader for a format is there. Asked for the first time, has
	// it compiled by another thread. The driver compiles it once more behind
	// that, and would hold up the first frame that uses it, so it is not there
	// until some time after:
	Answer Prepare(ID3D11Device *device, DXGI_FORMAT format);
	static inline DWORD driver_ms = 3000;
	// Goes on with a job until it is done or has read this many texels, and
	// returns how many it read. One job after the other, never two in turn.
	// 0 if it failed:
	uint64_t Run(ID3D11DeviceContext *context, Job &job, uint64_t texels);
	// After that. Never waits for the card:
	Answer Check(ID3D11DeviceContext *context, Job &job);
	// Gives back what jobs share on the card, up to some MiB. Not during one:
	void Rest();

private:
	struct Shader;
	struct Averages {
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11ShaderResourceView> view;
		ComPtr<ID3D11UnorderedAccessView> target;
		UINT width = 0, height = 0;
	};
	struct Blocks {
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11UnorderedAccessView> target;
	};

	void Use(ID3D11Device *device);
	bool Begin(ID3D11DeviceContext *context, Job &job);
	bool Room(Averages &averages, UINT width, UINT height);
	bool Pass(ID3D11DeviceContext *context, Job &job, ID3D11ShaderResourceView *source, UINT width, UINT height);

	unsigned generation = 1; // Counts the devices
	ComPtr<IUnknown> identity; // Of the device, whichever interface names it
	ID3D11Device *last = nullptr; // And the one that did last
	ComPtr<ID3D11Device> device;
	std::array<std::shared_ptr<Shader>, 5> shaders;
	ComPtr<ID3D11Buffer> constants, errors;
	ComPtr<ID3D11UnorderedAccessView> errors_target;
	std::array<Blocks, 2> blocks; // Of 8 and of 16 bytes
	std::array<Averages, 3> averages;
	std::vector<ComPtr<ID3D11Buffer>> answers;
};

} // namespace Mira
