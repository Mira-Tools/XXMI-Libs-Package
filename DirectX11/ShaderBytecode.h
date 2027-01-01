#pragma once

#include <windows.h>
#include <d3dcommon.h>
#include <D3Dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// The original bytecode of a shader the game created.
//
// Every one is kept for as long as the game runs, for ShaderRegex to patch and for hunting to save.
// A game creates tens of thousands, and next to none are ever asked for,
// so they are kept compressed, and once for all the shaders created from the same code.
class ShaderBytecode {
public:
	ShaderBytecode() = default;

	// Takes no lock of the caller's, and is best called without one, as it goes over all of the code.
	static ShaderBytecode Keep(UINT64 hash, const void *code, size_t size, bool (*read_model)(const void*, size_t, std::string*))
	{
		static std::mutex kept_mutex;
		static std::unordered_map<UINT64, std::weak_ptr<const Data>> kept;

		ShaderBytecode result;
		{
			std::lock_guard<std::mutex> lock(kept_mutex);
			auto i = kept.find(hash);
			if (i != kept.end())
				result.data = i->second.lock();
		}
		if (result.data && result.data->Holds(code, size))
			return result;

		auto data = std::make_shared<Data>();
		data->size = (ULONG)size;
		if (!read_model(code, size, &data->model))
			data->model.clear();
		if (!Compressor().Compress(code, (ULONG)size, &data->bytes))
			data->bytes.assign((const BYTE*)code, (const BYTE*)code + size);
		data->bytes.shrink_to_fit();
		result.data = data;

		std::lock_guard<std::mutex> lock(kept_mutex);
		kept[hash] = data;
		return result;
	}

	explicit operator bool() const { return !!data; }

	// Such as "vs_5_0", read when the code was still at hand. Empty if it could not be.
	const std::string& Model() const
	{
		static const std::string none;
		return data ? data->model : none;
	}

	// The code itself, or null should there not be the memory for it.
	Microsoft::WRL::ComPtr<ID3DBlob> Unpack() const
	{
		Microsoft::WRL::ComPtr<ID3DBlob> blob;

		if (!data || FAILED(D3DCreateBlob(data->size, &blob)) || !data->Unpack(blob->GetBufferPointer()))
			return nullptr;
		return blob;
	}

private:
	struct Data;

	// The system's own compression, which is part of Windows since 8. Without it the code is kept as it is.
	class Compressor {
		// XPRESS: a third of the size for the shaders tried, in about 10 us each. With Huffman it is little smaller and takes twice as long.
		static constexpr USHORT FORMAT = 0x0003;

		typedef LONG (NTAPI *tWorkSpaceSize)(USHORT, PULONG, PULONG);
		typedef LONG (NTAPI *tCompress)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
		typedef LONG (NTAPI *tDecompress)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);

		struct System {
			tCompress compress = nullptr;
			tDecompress decompress = nullptr;
			ULONG work_space = 0;

			System()
			{
				HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
				auto size = (tWorkSpaceSize)GetProcAddress(ntdll, "RtlGetCompressionWorkSpaceSize");
				auto c = (tCompress)GetProcAddress(ntdll, "RtlCompressBuffer");
				auto d = (tDecompress)GetProcAddress(ntdll, "RtlDecompressBufferEx");
				ULONG whole = 0, fragment = 0;

				if (!size || !c || !d || size(FORMAT, &whole, &fragment) < 0)
					return;
				work_space = (std::max)(whole, fragment);
				compress = c;
				decompress = d;
			}
		};

		static const System& Get()
		{
			static const System system;
			return system;
		}

		static void* WorkSpace(ULONG size)
		{
			// Shaders are created on several threads:
			static thread_local std::unique_ptr<BYTE[]> space;
			if (!space)
				space.reset(new BYTE[size]);
			return space.get();
		}

	public:
		// False if it cannot be done or does not make it any smaller.
		bool Compress(const void *from, ULONG size, std::vector<BYTE> *to) const
		{
			const System &system = Get();
			if (!system.compress)
				return false;

			static thread_local std::vector<BYTE> buffer;
			if (buffer.size() < size)
				buffer.resize(size);

			ULONG packed = 0;
			if (system.compress(FORMAT, (PUCHAR)from, size, buffer.data(), size, 4096, &packed, WorkSpace(system.work_space)) < 0 || packed >= size)
				return false;

			to->assign(buffer.begin(), buffer.begin() + packed);
			return true;
		}

		bool Decompress(const std::vector<BYTE> &from, void *to, ULONG size) const
		{
			const System &system = Get();
			ULONG unpacked = 0;

			return system.decompress(FORMAT, (PUCHAR)to, size, (PUCHAR)from.data(), (ULONG)from.size(), &unpacked, WorkSpace(system.work_space)) >= 0
				&& unpacked == size;
		}
	};

	struct Data {
		std::vector<BYTE> bytes; // Compressed if there are fewer than size
		ULONG size = 0;
		std::string model;

		bool Unpack(void *to) const
		{
			if (bytes.size() < size)
				return Compressor().Decompress(bytes, to, size);
			memcpy(to, bytes.data(), size);
			return true;
		}

		bool Holds(const void *code, size_t code_size) const
		{
			if (size != code_size)
				return false;
			std::unique_ptr<BYTE[]> copy(new BYTE[size]);
			return Unpack(copy.get()) && !memcmp(copy.get(), code, size);
		}
	};

	std::shared_ptr<const Data> data;
};
