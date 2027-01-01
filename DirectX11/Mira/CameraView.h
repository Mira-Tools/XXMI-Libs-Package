#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The part of Unreal Engine 4's View constants that follows the camera: found
// by what the numbers mean to each other, never by a fixed offset, and written
// again for another camera. Knows nothing of a graphics API or of the engine.
//
// Unreal's conventions throughout: centimetres, X forward, Y right, Z up; a
// vector is a row and goes to the left of a matrix, which is stored row by row.
namespace Mira::Camera {

// The rows of a perspective projection. x and y are 1/tan of half the angles,
// jx and jy the offset that temporal anti-aliasing adds, depth = a + b/z. With
// infinite reversed Z, a is 0 and b the near plane.
struct Lens {
	double x{},y{},jx{},jy{},a{},b{};
};
struct Eye {
	// axis[i] is world axis i seen by the camera: right, up, forward.
	double axis[3][3]{};
	double at[3]{};
	Lens lens;
};
struct View {
	Eye now,before;
	// The offsets of the lens without anti-aliasing.
	double plainX{},plainY{};
	// From pixels to clip space: scale x, y, then offset x, y.
	double rect[4]{};
	double width() const {return 2/rect[0];}
	double height() const {return -2/rect[1];}
	bool jittered() const {return now.lens.jx!=plainX || now.lens.jy!=plainY;}
};

// In the order Unreal Engine 4.26 declares them. The order only decides between
// fields that never differed while the layout was learnt.
enum class Field : uint8_t {
	TranslatedWorldToClip,WorldToClip,ClipToWorld,TranslatedWorldToView,ViewToTranslatedWorld,
	ViewToClip,ViewToClipNoAA,ClipToView,ClipToTranslatedWorld,SVPositionToTranslatedWorld,
	ScreenToWorld,ScreenToTranslatedWorld,
	ViewForward,ViewUp,ViewRight,WorldCameraOrigin,PreViewTranslation,
	PrevViewToClip,PrevWorldToClip,PrevTranslatedWorldToClip,PrevClipToView,
	PrevTranslatedWorldToView,PrevViewToTranslatedWorld,PrevWorldCameraOrigin,PrevPreViewTranslation,
	PrevClipToWorld,PrevScreenToTranslatedWorld,ClipToPrevClip,
	FieldOfView,PrevFieldOfViewHigh,FieldOfViewHigh,PrevFieldOfView,ScreenToViewSpace,CameraMovement,
	// Not in the public structure, but cheap to know should the game have added them.
	ClipToPrevClipWithAA,ClipToPrevClipWithoutTranslation,
	WorldToView,ViewToWorld,SVPositionToWorld,
	TranslatedWorldToClipNoAA,WorldToClipNoAA,ClipToViewNoAA,ClipToTranslatedWorldNoAA,ClipToWorldNoAA,
	PrevWorldToView,PrevViewToWorld,PrevClipToTranslatedWorld,PrevScreenToWorld,
	PrevViewToClipNoAA,PrevTranslatedWorldToClipNoAA,PrevWorldToClipNoAA,PrevClipToWorldNoAA,
	PrevViewForward,PrevViewUp,PrevViewRight,
	Count
};
const char *name_of(Field field);

// Constants as rows of four floats.
using Row=float[4];
inline constexpr size_t maxRows=1024;

struct Slot {
	uint16_t row,height;
	Field field;
};
struct Layout {
	std::vector<Slot> slots; // by row
	size_t rows{};           // up to the end of the last slot
	// Where to read a field. While two fields never differ, either place will do.
	std::array<int16_t,size_t(Field::Count)> places;
	Layout() {places.fill(-1);}
	bool has(Field field) const {return row_of(field)>=0;}
	int row_of(Field field) const {return places[size_t(field)];}
};

// Whether a projection matrix with positive reversed depth is somewhere in
// the constants. Everything else is turned away here.
bool looks_like_view(const Row *rows,size_t count);

// Learns a layout from the View constants of several frames. One frame rarely
// tells the present from the previous camera, or the camera from its copy.
class Learner {
public:
	Learner();
	~Learner();
	// Reads one set of constants; the best of a frame counts at commit().
	// Returns how many places it explains.
	unsigned offer(const Row *rows,size_t count);
	void commit();
	// The layout once it is certain. Null before.
	const Layout *layout() const;
	// What is known so far, for the log.
	struct Progress {
		unsigned frames{},turned{},moved{};
		std::string missing; // required fields not found yet
		// Rows of matrices that change with the camera and are not understood.
		// The picture may be wrong wherever a shader uses one.
		std::string others;
	};
	Progress progress() const;
	void reset();
private:
	struct Data;
	std::unique_ptr<Data> data;
};

// Reads the camera out of the constants and checks every slot against it.
// False, with the first field that disagrees, for anything but such a View.
bool read(const Layout &layout,const Row *rows,size_t count,View &out,Field *odd=nullptr);
// Writes every slot for another camera. rect, plainX and plainY must be the game's.
void write(const Layout &layout,Row *rows,const View &game,const View &shown);

bool same(const Eye &a,const Eye &b);

// Matrices the game works out from its camera on the CPU and hands over in
// other constants, such as the projection of a shadow onto the screen. They
// begin with the way from the screen to the world, so they can be led through
// the shown camera without knowing what follows.
class Carrier {
	// With the way between the two cameras, and without it.
	double screen[2][4][4]{},pixel[2][4][4]{},clip[2][4][4]{};
	double fromScreen[3][3]{},fromPixel[3][3]{},fromClip[3][3]{};
	double depth{},offset{};
	View game{},shown{};
	double forwards[4][4]{},forwardsNew[4][4]{},backwards[4][4]{},backwardsNew[4][4]{};
	bool ready{};
public:
	void set(const View &game,const View &shown);
	void clear() {ready=false;}
	bool active() const {return ready;}
	// Returns the number of matrices changed.
	unsigned apply(Row *rows,size_t count) const;
};
}
