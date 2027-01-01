#pragma once

#include <windows.h>
#include <d3dcompiler.h>

#include <cstddef>

// What the HLSL of the scripts was compiled to, kept for the next time they are loaded. Compiling takes milliseconds
// each, and hardly ever does one change between two reloads. Kept in memory, so it does not take cache_shaders, and
// nothing is ever taken from a file that is out of date.
//
// A result is given again when the source, its name, the macros, the entry, the target, the flags and everything the
// source includes are the same. What it includes is read again through the include handler of the call each time, so
// an include that changed, went away or is now found in another folder counts.
//
// Knows nothing of the engine: qaqr/tests/shader_compiles.cpp runs it. Under one lock, as all that loads scripts.
namespace Mira::ShaderCompiles {

	// Takes and returns what D3DCompile does, with the messages of the compiler.
	HRESULT Compile(const void *source, size_t bytes, const char *name, const D3D_SHADER_MACRO *macros, ID3DInclude *include,
			const char *entry, const char *target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **messages);

	// The scripts are about to be loaded. Lets go of what the last loads had no use for.
	void Loading();

	size_t Kept();
}
