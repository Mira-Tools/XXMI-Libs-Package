// What the HLSL of the scripts was compiled to: when it is given again, and when it has to be compiled anew.
#include <iostream>
#include <map>
#include <string>
#include "../../DirectX11/Mira/ShaderCompiles.cpp"
#pragma comment(lib, "d3dcompiler.lib")

namespace Compiles = Mira::ShaderCompiles;

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

// Finds a file next to the one that includes it, and in "shared/" otherwise. Counts what is open.
struct Files : ID3DInclude {
	std::map<std::string, std::string> files;
	int open = 0, opens = 0;

	STDMETHOD(Open)(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID *data, UINT *bytes) override
	{
		auto file = files.find(name);
		if (file == files.end())
			file = files.find(std::string("shared/") + name);
		if (file == files.end())
			return E_FAIL;
		char *copy = new char[file->second.size()];
		memcpy(copy, file->second.data(), file->second.size());
		*data = copy;
		*bytes = (UINT)file->second.size();
		open++;
		opens++;
		return S_OK;
	}
	STDMETHOD(Close)(LPCVOID data) override
	{
		delete[] static_cast<const char*>(data);
		open--;
		return S_OK;
	}
};

struct Result {
	HRESULT hr;
	ComPtr<ID3DBlob> code, messages;

	std::string bytes() const { return code ? std::string((const char*)code->GetBufferPointer(), code->GetBufferSize()) : ""; }
	std::string text() const { return messages ? std::string((const char*)messages->GetBufferPointer(), messages->GetBufferSize()) : ""; }
};

static const D3D_SHADER_MACRO pixel[] = { { "PIXEL_SHADER", "" }, { nullptr, nullptr } };
static const D3D_SHADER_MACRO pixel_one[] = { { "PIXEL_SHADER", "1" }, { nullptr, nullptr } };

struct Call {
	std::string source;
	const char *name = "a.hlsl";
	const D3D_SHADER_MACRO *macros = pixel;
	ID3DInclude *include = nullptr;
	const char *entry = "main", *target = "ps_5_0";
	UINT flags = 0;

	Result ours() const
	{
		Result r;
		r.hr = Compiles::Compile(source.data(), source.size(), name, macros, include, entry, target, flags, 0, &r.code, &r.messages);
		return r;
	}
	Result theirs() const
	{
		Result r;
		r.hr = D3DCompile(source.data(), source.size(), name, macros, include, entry, target, flags, 0, &r.code, &r.messages);
		return r;
	}
};

// Whether two calls in a row give what the compiler does, and the second without it:
static bool kept(const Call &call)
{
	const Result first = call.ours(), second = call.ours(), real = call.theirs();
	check(first.hr == real.hr && second.hr == real.hr && first.bytes() == real.bytes() && second.bytes() == real.bytes(), "the code is that of the compiler");
	check(first.text() == real.text() && second.text() == real.text(), "the messages are those of the compiler");
	return first.code && first.code == second.code;
}

int main()
{
	const std::string plain = "float4 main(float4 p : SV_Position) : SV_Target { return p * 2; }\nfloat4 other() : SV_Target { return 1; }\n";
	Files files;
	files.files = { { "shared/common.h", "#include \"deep.h\"\nfloat4 common(float4 p) { return p * SCALE; }\n" }, { "deep.h", "#define SCALE 3\n" } };
	const std::string including = "#include \"common.h\"\n#include <deep.h>\nfloat4 main(float4 p : SV_Position) : SV_Target { return common(p); }\n";

	Compiles::Loading();
	check(kept({ plain }), "an unchanged source is not compiled again");
	check(kept({ plain, "a.hlsl", pixel, &files }), "nor is one that includes nothing");
	check(kept({ plain, "a.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE }), "nor with the include handler of the compiler");

	// Anything else that changes counts:
	const ComPtr<ID3DBlob> known = Call{ plain }.ours().code;
	check(Call{ plain }.ours().code == known, "the result stays");
	for (const Call &call : { Call{ plain + " " }, Call{ plain, "b.hlsl" }, Call{ plain, "a.hlsl", pixel_one }, Call{ plain, "a.hlsl", nullptr },
			Call{ plain, "a.hlsl", pixel, nullptr, "other" }, Call{ plain, "a.hlsl", pixel, nullptr, "main", "ps_4_0" },
			Call{ plain, "a.hlsl", pixel, nullptr, "main", "ps_5_0", D3DCOMPILE_SKIP_OPTIMIZATION } }) {
		check(call.ours().code != known, "another source, name, macro, entry, target or flag is compiled");
		check(kept(call), "and kept next to the first");
	}
	check(Call{ plain }.ours().code == known, "which is still there");

	// Files that are included:
	const Call nested{ including, "a.hlsl", pixel, &files };
	check(kept(nested), "a source with unchanged includes is not compiled again");
	ComPtr<ID3DBlob> before = nested.ours().code;
	files.opens = 0;
	check(nested.ours().code == before && files.opens == 3, "its includes are read again each time");

	files.files["deep.h"] = "#define SCALE 4\n";
	ComPtr<ID3DBlob> after = nested.ours().code;
	check(after != before && nested.ours().bytes() == nested.theirs().bytes(), "an include of an include that changed");
	files.files["common.h"] = "#define SCALE 9\nfloat4 common(float4 p) { return p + 1; }\n";
	check(nested.ours().code != after && nested.ours().bytes() == nested.theirs().bytes(), "an include that is now found elsewhere");
	files.files.erase("common.h");
	files.files.erase("deep.h");
	check(FAILED(nested.ours().hr), "an include that is gone fails as it does without");
	check(nested.ours().text() == nested.theirs().text(), "with the same message");
	files.files["deep.h"] = "#define SCALE 4\n";
	check(nested.ours().bytes() == nested.theirs().bytes() && kept(nested), "and is found again when it is back");
	check(!files.open, "whatever was opened is closed");

	// What the compiler's own handler opens is not known:
	check(!kept({ "#ifdef NEVER\n#include \"none.h\"\n#endif\n" + plain, "a.hlsl", pixel, D3D_COMPILE_STANDARD_FILE_INCLUDE }), "a source with includes it cannot see is always compiled");

	// Messages:
	check(kept({ "float4 main(float4 p : SV_Position) : SV_Target { float2 q = p; return q.xyxy; }\n" }), "one with warnings is kept with them");
	check(!Call{ "float4 main(float4 p : SV_Position) : SV_Target { float2 q = p; return q.xyxy; }\n" }.ours().text().empty(), "and tells them each time");
	const size_t count = Compiles::Kept();
	const Call broken{ "float4 main() : SV_Target { return missing; }\n" };
	check(FAILED(broken.ours().hr) && !broken.ours().text().empty() && !broken.ours().code, "one that fails tells why each time");
	check(Compiles::Kept() == count, "and is not kept");

	// What the scripts no longer use goes, after they were loaded without it a few times:
	Compiles::Loading();
	check(Call{ plain }.ours().code == known, "kept for the next load");
	Compiles::Loading();
	Compiles::Loading();
	check(Call{ plain }.ours().code == known && Compiles::Kept() == 1, "others are let go of");
	Compiles::Loading();
	Compiles::Loading();
	Compiles::Loading();
	check(Compiles::Kept() == 0, "and so is the last");

	if (failures)
		return 1;
	std::cout << "shader compiles: all checks passed\n";
	return 0;
}
