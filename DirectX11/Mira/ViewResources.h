#pragma once

#include <d3d11.h>

// The resource of a view. It never changes, but asking Direct3D takes and returns a reference, which for the eight
// textures that scripts check in every draw call of a character was a tenth of all they take.
//
// What is known of a view goes the moment the view does: it holds an object of ours, which Direct3D lets go of when it
// destroys the view, and only then another one can come to be at the same address.
namespace Mira::ViewResources {

	// Without a reference, which the view has. The caller holds the view. From any thread.
	ID3D11Resource *Of(ID3D11ShaderResourceView *view);

	// How many views are known, for the test:
	unsigned Known();
}
