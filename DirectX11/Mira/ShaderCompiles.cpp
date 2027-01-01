#include "ShaderCompiles.h"

#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace Mira::ShaderCompiles {

namespace {

// How many loads without a use it outlasts, as a Mod is switched off and on again:
constexpr unsigned LOADS_KEPT = 2;

// 128 bits of everything added, where each part counts with its length.
class Digest {
	uint64_t a = 0xcbf29ce484222325, b = 0x9e3779b97f4a7c15;

	void Mix(uint64_t word)
	{
		a = (a ^ word) * 0xff51afd7ed558ccd;
		a ^= a >> 32;
		b = (b + word) * 0xc4ceb9fe1a85ec53;
		b ^= b >> 29;
	}

public:
	void Add(const void *data, size_t bytes)
	{
		auto at = static_cast<const char*>(data);

		Mix(bytes);
		for (uint64_t word; bytes >= sizeof(word); at += sizeof(word), bytes -= sizeof(word)) {
			memcpy(&word, at, sizeof(word));
			Mix(word);
		}
		uint64_t rest = 0;
		memcpy(&rest, at, bytes);
		Mix(rest);
	}
	void Add(const char *text)
	{
		// None is not the same as an empty one:
		Mix(text != nullptr);
		if (text)
			Add(text, strlen(text));
	}

	using Value = std::pair<uint64_t, uint64_t>;
	Value Get() const { return { a, b }; }

	static Value Of(const void *data, size_t bytes)
	{
		Digest digest;
		digest.Add(data, bytes);
		return digest.Get();
	}
};

// One call of the compiler to the include handler. They nest as the files do.
struct IncludeCall {
	bool open;
	D3D_INCLUDE_TYPE type;
	std::string file;
	size_t parent; // which Open the file with the #include came from, NONE: the source itself
	Digest::Value content;
};
constexpr size_t NONE = ~size_t(0);

// Hands on the calls of the compiler, and notes them.
class Recorder : public ID3DInclude {
	ID3DInclude *to;
	std::vector<std::pair<const void*, size_t>> opened;

public:
	std::vector<IncludeCall> calls;

	explicit Recorder(ID3DInclude *to) : to(to) {}

	STDMETHOD(Open)(D3D_INCLUDE_TYPE type, LPCSTR file, LPCVOID parent_data, LPCVOID *data, UINT *bytes) override
	{
		size_t parent = NONE;
		for (const auto &file : opened) {
			if (file.first == parent_data)
				parent = file.second;
		}

		const HRESULT hr = to->Open(type, file, parent_data, data, bytes);
		if (SUCCEEDED(hr)) {
			opened.emplace_back(*data, calls.size());
			calls.push_back({ true, type, file, parent, Digest::Of(*data, *bytes) });
		}
		return hr;
	}
	STDMETHOD(Close)(LPCVOID data) override
	{
		auto file = std::find_if(opened.rbegin(), opened.rend(), [&](const auto &file) { return file.first == data; });
		if (file != opened.rend())
			opened.erase(std::next(file).base());
		calls.push_back({ false });
		return to->Close(data);
	}
};

// Whether the include handler gives the same files as it did the compiler.
bool SameIncludes(const std::vector<IncludeCall> &calls, ID3DInclude *include)
{
	std::vector<const void*> data(calls.size());
	std::vector<size_t> opened;
	bool same = true;

	for (size_t i = 0; i < calls.size() && same; i++) {
		const IncludeCall &call = calls[i];
		if (!call.open) {
			include->Close(data[opened.back()]);
			opened.pop_back();
			continue;
		}

		UINT bytes = 0;
		if (FAILED(include->Open(call.type, call.file.c_str(), call.parent == NONE ? nullptr : data[call.parent], &data[i], &bytes)))
			same = false;
		else {
			opened.push_back(i);
			same = Digest::Of(data[i], bytes) == call.content;
		}
	}
	for (; !opened.empty(); opened.pop_back())
		include->Close(data[opened.back()]);

	return same;
}

struct Compiled {
	ComPtr<ID3DBlob> code, messages;
	std::vector<IncludeCall> includes;
	unsigned used; // the load
};

std::map<Digest::Value, Compiled> kept;
unsigned load;

} // namespace

HRESULT Compile(const void *source, size_t bytes, const char *name, const D3D_SHADER_MACRO *macros, ID3DInclude *include,
		const char *entry, const char *target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **messages)
{
	// The compiler's own handler does not tell what it opens:
	const bool unseen = include == D3D_COMPILE_STANDARD_FILE_INCLUDE
		&& std::string_view(static_cast<const char*>(source), bytes).find("include") != std::string_view::npos;
	if (unseen)
		return D3DCompile(source, bytes, name, macros, include, entry, target, flags, effect_flags, code, messages);

	Digest digest;
	digest.Add(source, bytes);
	for (const char *part : { name, entry, target })
		digest.Add(part);
	for (const D3D_SHADER_MACRO *macro = macros; macro && macro->Name; macro++) {
		digest.Add(macro->Name);
		digest.Add(macro->Definition);
	}
	const UINT settings[] = { flags, effect_flags, include == D3D_COMPILE_STANDARD_FILE_INCLUDE, include != nullptr };
	digest.Add(settings, sizeof(settings));

	auto found = kept.find(digest.Get());
	if (found != kept.end() && SameIncludes(found->second.includes, include)) {
		found->second.used = load;
		if (messages)
			found->second.messages.CopyTo(messages);
		return found->second.code.CopyTo(code);
	}

	Compiled compiled;
	HRESULT hr;
	if (include && include != D3D_COMPILE_STANDARD_FILE_INCLUDE) {
		Recorder recorder(include);
		hr = D3DCompile(source, bytes, name, macros, &recorder, entry, target, flags, effect_flags, &compiled.code, &compiled.messages);
		compiled.includes = std::move(recorder.calls);
	} else {
		hr = D3DCompile(source, bytes, name, macros, include, entry, target, flags, effect_flags, &compiled.code, &compiled.messages);
	}

	if (messages)
		compiled.messages.CopyTo(messages);
	compiled.code.CopyTo(code);
	if (SUCCEEDED(hr) && compiled.code) {
		compiled.used = load;
		kept.insert_or_assign(digest.Get(), std::move(compiled));
	}
	return hr;
}

void Loading()
{
	load++;
	std::erase_if(kept, [](const auto &shader) { return load - shader.second.used > LOADS_KEPT; });
}

size_t Kept()
{
	return kept.size();
}

} // namespace Mira::ShaderCompiles
