#include "CameraFrames.h"
#include <algorithm>
#include <cmath>

namespace Mira::Camera {
namespace {
// The place and direction, without the lens. Far from the world's origin the
// game's previous camera is the same number, or its opposite's opposite.
bool here(const Eye &a,const Eye &b) {
	for (int i=0;i<3;++i) {
		if (std::abs(a.at[i]-b.at[i])>2e-7*std::abs(b.at[i])+1e-4) return false;
		for (int j=0;j<3;++j) if (std::abs(a.axis[i][j]-b.axis[i][j])>1e-6) return false;
	}
	return true;
}
bool offset_alike(const Eye &a,const Eye &b) {
	return std::abs(a.lens.jx-b.lens.jx)<1e-7 && std::abs(a.lens.jy-b.lens.jy)<1e-7;
}
// The camera is another one than a frame ago, so the same camera is the same frame.
bool distinct(const View &v) {return !here(v.now,v.before) || !offset_alike(v.now,v.before);}
}

void Frames::reset() {
	tracks.clear();
	main=-1;
}
const Frames::Frame *Frames::latest() const {
	return main<0 || tracks[main].frames.empty()?nullptr:&tracks[main].frames.back();
}
uint64_t Frames::unseen() const {return main<0?~0ull:epoch-tracks[main].seen;}

void Frames::present(double windowAspect) {
	aspect=windowAspect;
	int best=-1;
	for (size_t i=0;i<tracks.size();++i) {
		auto &t=tracks[i];
		double now=0;
		if (t.uploads) {
			// The main view is large, shaped like the window, anti-aliased over
			// time, and handed to more passes than any other.
			now=t.width*t.height*(1+.125*std::min(t.uploads,8u));
			if (aspect>0 && std::abs(t.width/t.height-aspect)>.03*aspect) now*=.25;
			if (!t.jittered) now*=.5;
		}
		t.score=t.fresh?now:(t.score+now)/2;
		t.fresh=false;
		t.uploads=0;
		if (best<0 || t.score>tracks[best].score) best=int(i);
	}
	if (best>=0 && best!=main && (main<0 || tracks[best].score>1.5*tracks[main].score || epoch-tracks[main].seen>2)) main=best;
	++epoch;
	// Tracks that are gone, the main one excepted: a menu may only hide it.
	for (size_t i=tracks.size();i-->0;) if (int(i)!=main && epoch-tracks[i].seen>30) {
		tracks.erase(tracks.begin()+ptrdiff_t(i));
		if (main>int(i)) --main;
	}
}

bool Frames::ours(const View &view) const {
	if (main<0) return false;
	const auto &f=tracks[main].frames;
	// The shown camera may all but rest in the game's. The game's own numbers
	// are then the same to the last bit, and ours are not.
	if (std::any_of(f.begin(),f.end(),[&](const Frame &x) {return same(view.now,x.game.now);})) return false;
	return std::any_of(f.begin(),f.end(),[&](const Frame &x) {
		return !same(x.shown.now,x.game.now) && here(view.now,x.shown.now) && offset_alike(view.now,x.shown.now);
	});
}

Frames::Track &Frames::track_of(const View &view) {
	// The same camera, for a pass at another size as well.
	for (auto &t:tracks)
		for (auto f=t.frames.rbegin();f!=t.frames.rend() && f->epoch+1>=epoch;++f)
			if (same(f->game.now,view.now)) return t;
	// The camera it says it was a frame ago. The resolution may follow the load.
	for (auto &t:tracks)
		if (std::abs(t.width-view.width())<.5+.35*t.width && !t.frames.empty() && here(t.frames.back().game.now,view.before)) return t;
	// A cut: the same picture from elsewhere.
	for (auto &t:tracks)
		if (std::abs(t.width-view.width())<.5 && std::abs(t.height-view.height())<.5 && t.jittered==view.jittered() && t.seen!=epoch) return t;
	if (tracks.size()<keptTracks) {
		tracks.push_back({});
		tracks.back().fresh=true;
		return tracks.back();
	}
	size_t oldest=main==0;
	for (size_t i=0;i<tracks.size();++i) if (int(i)!=main && tracks[i].seen<tracks[oldest].seen) oldest=i;
	tracks[oldest]={};
	tracks[oldest].fresh=true;
	return tracks[oldest];
}

const Frames::Frame *Frames::place(const View &view,uint64_t content,Pilot &pilot) {
	auto &t=track_of(view);
	const bool isMain=main>=0 && &t==&tracks[main];
	if (t.seen!=epoch || view.width()>t.width) {
		t.width=view.width();
		t.height=view.height();
	}
	++t.uploads;
	t.seen=epoch;
	t.jittered=view.jittered();
	// Another copy of a frame that already has its answer. The game may fill
	// buffers for the next frame while this one is still on its way.
	for (auto f=t.frames.rbegin();f!=t.frames.rend() && f->epoch+1>=epoch;++f) {
		if (!same(f->game.now,view.now) || !here(f->game.before,view.before)) continue;
		if (f->content!=content && f->epoch!=epoch && !distinct(view)) continue;
		if (!isMain) return nullptr;
		// A pass may draw to a rectangle of its own.
		std::copy(std::begin(view.rect),std::end(view.rect),f->game.rect);
		std::copy(std::begin(view.rect),std::end(view.rect),f->shown.rect);
		return &*f;
	}
	const Frame *last{};
	for (auto f=t.frames.rbegin();f!=t.frames.rend() && !last;++f) if (here(f->game.now,view.before)) last=&*f;
	Frame frame{view,view,epoch,content};
	if (isMain) {
		const bool cut=!last && !t.frames.empty();
		// The game's depth range and anti-aliasing stay whatever is shown.
		auto dress=[](Eye eye,const Lens &lens) {
			eye.lens={eye.lens.x,eye.lens.y,lens.jx,lens.jy,lens.a,lens.b};
			return eye;
		};
		frame.shown.now=dress(pilot.steer(view,cut),view.now.lens);
		if (last && !same(last->shown.now,last->game.now)) frame.shown.before=dress(last->shown.now,view.before.lens);
		// After a cut there is no frame before, for the shown camera either.
		else if (cut && !same(frame.shown.now,view.now)) frame.shown.before=dress(frame.shown.now,view.before.lens);
	}
	if (t.frames.size()>=keptFrames) t.frames.erase(t.frames.begin());
	t.frames.push_back(frame);
	return isMain?&t.frames.back():nullptr;
}
}
