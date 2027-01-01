#pragma once
#include "CameraView.h"
#include <vector>

// Tells the main view from shadows, reflections and character screens, and
// remembers what was shown in place of each of its frames, so that the next
// frame's motion vectors start from there.
namespace Mira::Camera {
// Chooses what to show instead of the game's camera. Called once per frame.
struct Pilot {
	// cut: the game's camera did not come here from the last frame.
	virtual Eye steer(const View &game,bool cut)=0;
protected:
	~Pilot()=default;
};

class Frames {
public:
	struct Frame {
		View game,shown;
		uint64_t epoch{};
		uint64_t content{};
		// Nothing to write: the game's own picture.
		bool plain() const {return same(game.now,shown.now) && same(game.before,shown.before);}
	};
	// Once per Present. aspect is that of the window, 0 when unknown.
	void present(double aspect);
	// The frame this view belongs to, or null when it is not the main view.
	// content tells sets of constants apart that name the same camera.
	const Frame *place(const View &view,uint64_t content,Pilot &pilot);
	// The view is one of ours: the game's memory was already written.
	bool ours(const View &view) const;
	// The latest frame of the main view, null before the first.
	const Frame *latest() const;
	// Presents since the main view was last seen, large before the first.
	uint64_t unseen() const;
	void reset();
private:
	struct Track {
		std::vector<Frame> frames; // oldest first
		uint64_t seen{};
		unsigned uploads{};
		double width{},height{},score{};
		bool jittered{},fresh{};
	};
	std::vector<Track> tracks;
	uint64_t epoch=2;
	double aspect{};
	int main=-1;
	static constexpr size_t keptFrames=6,keptTracks=8;
	Track &track_of(const View &view);
};
}
