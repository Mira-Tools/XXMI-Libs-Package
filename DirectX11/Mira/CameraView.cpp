#include "CameraView.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

namespace Mira::Camera {
namespace {
constexpr size_t fieldCount=size_t(Field::Count);
static_assert(fieldCount<=64);
constexpr const char *fieldNames[fieldCount]={
	"TranslatedWorldToClip","WorldToClip","ClipToWorld","TranslatedWorldToView","ViewToTranslatedWorld",
	"ViewToClip","ViewToClipNoAA","ClipToView","ClipToTranslatedWorld","SVPositionToTranslatedWorld",
	"ScreenToWorld","ScreenToTranslatedWorld",
	"ViewForward","ViewUp","ViewRight","WorldCameraOrigin","PreViewTranslation",
	"PrevViewToClip","PrevWorldToClip","PrevTranslatedWorldToClip","PrevClipToView",
	"PrevTranslatedWorldToView","PrevViewToTranslatedWorld","PrevWorldCameraOrigin","PrevPreViewTranslation",
	"PrevClipToWorld","PrevScreenToTranslatedWorld","ClipToPrevClip",
	"FieldOfView","PrevFieldOfView.zw","FieldOfView.zw","PrevFieldOfView","ScreenToViewSpace","CameraMovement",
	"ClipToPrevClipWithAA","ClipToPrevClipWithoutTranslation",
	"WorldToView","ViewToWorld","SVPositionToWorld",
	"TranslatedWorldToClipNoAA","WorldToClipNoAA","ClipToViewNoAA","ClipToTranslatedWorldNoAA","ClipToWorldNoAA",
	"PrevWorldToView","PrevViewToWorld","PrevClipToTranslatedWorld","PrevScreenToWorld",
	"PrevViewToClipNoAA","PrevTranslatedWorldToClipNoAA","PrevWorldToClipNoAA","PrevClipToWorldNoAA",
	"PrevViewForward","PrevViewUp","PrevViewRight",
};
constexpr uint64_t bit(Field f) {return 1ull<<unsigned(f);}

enum class Shape {Matrix,Vector,Low,High,Four};
constexpr Shape shape_of(Field f) {
	switch (f) {
	case Field::ViewForward: case Field::ViewUp: case Field::ViewRight:
	case Field::PrevViewForward: case Field::PrevViewUp: case Field::PrevViewRight:
	case Field::WorldCameraOrigin: case Field::PreViewTranslation:
	case Field::PrevWorldCameraOrigin: case Field::PrevPreViewTranslation:
	case Field::CameraMovement: return Shape::Vector;
	case Field::FieldOfView: case Field::PrevFieldOfView: return Shape::Low;
	case Field::FieldOfViewHigh: case Field::PrevFieldOfViewHigh: return Shape::High;
	case Field::ScreenToViewSpace: return Shape::Four;
	default: return Shape::Matrix;
	}
}

struct Mat {double v[4][4];};
// A product and the size of the terms behind each element, which bounds the
// rounding of the game's single precision wherever large terms cancel.
struct Sized {double v[4][4],s[4][4];};

inline void times(const double (&a)[4][4],const double (&b)[4][4],double (&out)[4][4]) {
	for (int i=0;i<4;++i) for (int j=0;j<4;++j)
		out[i][j]=a[i][0]*b[0][j]+a[i][1]*b[1][j]+a[i][2]*b[2][j]+a[i][3]*b[3][j];
}
inline Mat operator*(const Mat &a,const Mat &b) {
	Mat r;
	times(a.v,b.v,r.v);
	return r;
}
inline Sized operator*(const Sized &a,const Sized &b) {
	Sized r;
	times(a.v,b.v,r.v);
	times(a.s,b.s,r.s);
	return r;
}
inline void set(Mat &m,const double (&v)[4][4]) {std::memcpy(m.v,v,sizeof v);}
inline void set(Sized &m,const double (&v)[4][4]) {
	std::memcpy(m.v,v,sizeof v);
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) m.s[i][j]=std::abs(v[i][j]);
}
// Translation by t before m, and after m.
inline void before(double (&m)[4][4],const double (&t)[3]) {
	for (int j=0;j<4;++j) m[3][j]+=t[0]*m[0][j]+t[1]*m[1][j]+t[2]*m[2][j];
}
inline void after(double (&m)[4][4],const double (&t)[3]) {
	for (int i=0;i<4;++i) for (int j=0;j<3;++j) m[i][j]+=m[i][3]*t[j];
}
inline Mat moved_before(Mat m,const double (&t)[3]) {before(m.v,t);return m;}
inline Mat moved_after(Mat m,const double (&t)[3]) {after(m.v,t);return m;}
inline Sized moved_before(Sized m,const double (&t)[3]) {
	const double size[3]{std::abs(t[0]),std::abs(t[1]),std::abs(t[2])};
	before(m.v,t);
	before(m.s,size);
	return m;
}
inline Sized moved_after(Sized m,const double (&t)[3]) {
	const double size[3]{std::abs(t[0]),std::abs(t[1]),std::abs(t[2])};
	after(m.v,t);
	after(m.s,size);
	return m;
}

template<class M> M projection(const Lens &l,double jx,double jy) {
	M m;
	set(m,{{l.x,0,0,0},{0,l.y,0,0},{jx,jy,l.a,1},{0,0,l.b,0}});
	return m;
}
template<class M> M unprojection(const Lens &l,double jx,double jy) {
	M m;
	set(m,{{1/l.x,0,0,0},{0,1/l.y,0,0},{0,0,0,1/l.b},{-jx/l.x,-jy/l.y,1,-l.a/l.b}});
	return m;
}
template<class M> M turn(const Eye &e) {
	const auto &a=e.axis;
	M m;
	set(m,{{a[0][0],a[0][1],a[0][2],0},{a[1][0],a[1][1],a[1][2],0},{a[2][0],a[2][1],a[2][2],0},{0,0,0,1}});
	return m;
}
template<class M> M unturn(const Eye &e) {
	const auto &a=e.axis;
	M m;
	set(m,{{a[0][0],a[1][0],a[2][0],0},{a[0][1],a[1][1],a[2][1],0},{a[0][2],a[1][2],a[2][2],0},{0,0,0,1}});
	return m;
}
// Screen xy times depth, and depth, to clip space.
template<class M> M unscreen(const Lens &l) {
	M m;
	set(m,{{1,0,0,0},{0,1,0,0},{0,0,l.a,1},{0,0,l.b,0}});
	return m;
}
template<class M> M pixels(const double (&r)[4]) {
	M m;
	set(m,{{r[0],0,0,0},{0,r[1],0,0},{0,0,1,0},{r[2],r[3],0,1}});
	return m;
}

// Every matrix field of a view, worked out when first asked for.
template<class M> class Fields {
	const View &view;
	double toWorld[3],toOrigin[3],prevToWorld[3],prevToOrigin[3],step[3];
	M made[fieldCount];
	uint64_t have{};
	M make(Field f) {
		const Eye &n=view.now,&p=view.before;
		const double px=view.plainX,py=view.plainY;
		using enum Field;
		switch (f) {
		case ViewToClip: return projection<M>(n.lens,n.lens.jx,n.lens.jy);
		case ViewToClipNoAA: return projection<M>(n.lens,px,py);
		case ClipToView: return unprojection<M>(n.lens,n.lens.jx,n.lens.jy);
		case ClipToViewNoAA: return unprojection<M>(n.lens,px,py);
		case TranslatedWorldToView: return turn<M>(n);
		case ViewToTranslatedWorld: return unturn<M>(n);
		case TranslatedWorldToClip: return at(TranslatedWorldToView)*at(ViewToClip);
		case TranslatedWorldToClipNoAA: return at(TranslatedWorldToView)*at(ViewToClipNoAA);
		case ClipToTranslatedWorld: return at(ClipToView)*at(ViewToTranslatedWorld);
		case ClipToTranslatedWorldNoAA: return at(ClipToViewNoAA)*at(ViewToTranslatedWorld);
		case WorldToView: return moved_before(at(TranslatedWorldToView),toOrigin);
		case ViewToWorld: return moved_after(at(ViewToTranslatedWorld),toWorld);
		case WorldToClip: return moved_before(at(TranslatedWorldToClip),toOrigin);
		case WorldToClipNoAA: return moved_before(at(TranslatedWorldToClipNoAA),toOrigin);
		case ClipToWorld: return moved_after(at(ClipToTranslatedWorld),toWorld);
		case ClipToWorldNoAA: return moved_after(at(ClipToTranslatedWorldNoAA),toWorld);
		case SVPositionToTranslatedWorld: return pixels<M>(view.rect)*at(ClipToTranslatedWorld);
		case SVPositionToWorld: return moved_after(at(SVPositionToTranslatedWorld),toWorld);
		case ScreenToTranslatedWorld: return unscreen<M>(n.lens)*at(ClipToTranslatedWorld);
		case ScreenToWorld: return moved_after(at(ScreenToTranslatedWorld),toWorld);
		case PrevViewToClip: return projection<M>(p.lens,p.lens.jx,p.lens.jy);
		case PrevViewToClipNoAA: return projection<M>(p.lens,px,py);
		case PrevClipToView: return unprojection<M>(p.lens,p.lens.jx,p.lens.jy);
		case PrevTranslatedWorldToView: return turn<M>(p);
		case PrevViewToTranslatedWorld: return unturn<M>(p);
		case PrevTranslatedWorldToClip: return at(PrevTranslatedWorldToView)*at(PrevViewToClip);
		case PrevTranslatedWorldToClipNoAA: return at(PrevTranslatedWorldToView)*at(PrevViewToClipNoAA);
		case PrevClipToTranslatedWorld: return at(PrevClipToView)*at(PrevViewToTranslatedWorld);
		case PrevWorldToView: return moved_before(at(PrevTranslatedWorldToView),prevToOrigin);
		case PrevViewToWorld: return moved_after(at(PrevViewToTranslatedWorld),prevToWorld);
		case PrevWorldToClip: return moved_before(at(PrevTranslatedWorldToClip),prevToOrigin);
		case PrevWorldToClipNoAA: return moved_before(at(PrevTranslatedWorldToClipNoAA),prevToOrigin);
		case PrevClipToWorld: return moved_after(at(PrevClipToTranslatedWorld),prevToWorld);
		case PrevClipToWorldNoAA:
			return moved_after(unprojection<M>(p.lens,px,py)*at(PrevViewToTranslatedWorld),prevToWorld);
		// Unreal rebuilds the clip position with the present projection.
		case PrevScreenToTranslatedWorld: return unscreen<M>(n.lens)*at(PrevClipToTranslatedWorld);
		case PrevScreenToWorld: return moved_after(at(PrevScreenToTranslatedWorld),prevToWorld);
		case ClipToPrevClip: return moved_after(at(ClipToTranslatedWorldNoAA),step)*at(PrevTranslatedWorldToClipNoAA);
		case ClipToPrevClipWithAA: return moved_after(at(ClipToTranslatedWorld),step)*at(PrevTranslatedWorldToClip);
		case ClipToPrevClipWithoutTranslation: return at(ClipToTranslatedWorldNoAA)*at(PrevTranslatedWorldToClipNoAA);
		default: return M{};
		}
	}
public:
	explicit Fields(const View &v) : view(v) {
		for (int i=0;i<3;++i) {
			toWorld[i]=v.now.at[i];
			toOrigin[i]=-v.now.at[i];
			prevToWorld[i]=v.before.at[i];
			prevToOrigin[i]=-v.before.at[i];
			step[i]=v.now.at[i]-v.before.at[i];
		}
	}
	const M &at(Field f) {
		auto &m=made[size_t(f)];
		if (!(have&bit(f))) {
			m=make(f);
			have|=bit(f);
		}
		return m;
	}
};

// The value of a field that is not a matrix, and the size of its terms.
void small_field(Field f,const View &v,double (&out)[4],double (&size)[4]) {
	auto column=[&](const Eye &e,int c) {
		for (int i=0;i<3;++i) {
			out[i]=e.axis[i][c];
			size[i]=1;
		}
	};
	auto place=[&](const Eye &e,double sign) {
		for (int i=0;i<3;++i) {
			out[i]=sign*e.at[i];
			// A copy of the same number.
			size[i]=std::abs(e.at[i])*.05;
		}
	};
	auto angles=[&](const Lens &l,int first) {
		out[first]=2*std::atan(1/l.x);
		out[first+1]=2*std::atan(1/l.y);
		size[first]=size[first+1]=1;
	};
	switch (f) {
	case Field::ViewForward: column(v.now,2);break;
	case Field::ViewUp: column(v.now,1);break;
	case Field::ViewRight: column(v.now,0);break;
	case Field::PrevViewForward: column(v.before,2);break;
	case Field::PrevViewUp: column(v.before,1);break;
	case Field::PrevViewRight: column(v.before,0);break;
	case Field::WorldCameraOrigin: place(v.now,1);break;
	case Field::PreViewTranslation: place(v.now,-1);break;
	case Field::PrevWorldCameraOrigin: place(v.before,1);break;
	case Field::PrevPreViewTranslation: place(v.before,-1);break;
	case Field::CameraMovement:
		for (int i=0;i<3;++i) {
			out[i]=v.now.at[i]-v.before.at[i];
			size[i]=std::abs(v.now.at[i])*.05+std::abs(out[i]);
		}
		break;
	case Field::FieldOfView: angles(v.now.lens,0);break;
	case Field::FieldOfViewHigh: angles(v.now.lens,2);break;
	case Field::PrevFieldOfView: angles(v.before.lens,0);break;
	case Field::PrevFieldOfViewHigh: angles(v.before.lens,2);break;
	default: break;
	}
}

constexpr double tolerance=4e-6,nothing=1e-8;
inline bool agrees(float got,double want,double size) {return std::abs(got-want)<=tolerance*size+nothing;}

inline bool matches(const Row *r,const Sized &m) {
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) if (!agrees(r[i][j],m.v[i][j],m.s[i][j])) return false;
	return true;
}
// Texture space of the whole buffer to view space at depth 1. The buffer is
// not smaller than the view and holds whole pixels.
bool screen_to_view(const Row &r,const View &v) {
	if (!v.rect[0]) return false;
	const auto &l=v.now.lens;
	const double w=r[0]*l.x*v.width()/2,h=-r[1]*l.y*v.height()/2;
	return agrees(r[2],v.rect[2]/l.x,std::abs(v.rect[2]/l.x)) && agrees(r[3],v.rect[3]/l.y,std::abs(v.rect[3]/l.y)) &&
		w>=v.width()*(1-1e-5) && h>=v.height()*(1-1e-5) && w<=65536 && h<=65536 &&
		std::abs(w-std::round(w))<=w*1e-5 && std::abs(h-std::round(h))<=h*1e-5;
}
bool matches_small(const Row &r,Field f,const View &v) {
	if (f==Field::ScreenToViewSpace) return screen_to_view(r,v);
	double want[4]{},size[4]{};
	small_field(f,v,want,size);
	const auto shape=shape_of(f);
	const int first=shape==Shape::High?2:0,last=shape==Shape::Vector?3:first+2;
	for (int i=first;i<last;++i) if (!agrees(r[i],want[i],size[i])) return false;
	return true;
}

inline double dot3(const double *a,const double *b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}

bool lens_at(const Row *r,Lens &l) {
	if (r[0][1]!=0 || r[0][2]!=0 || r[0][3]!=0 || r[1][0]!=0 || r[1][2]!=0 || r[1][3]!=0 || r[2][3]!=1 ||
		r[3][0]!=0 || r[3][1]!=0 || r[3][3]!=0) return false;
	l={r[0][0],r[1][1],r[2][0],r[2][1],r[2][2],r[3][2]};
	return l.x>.05 && l.x<200 && l.y>.05 && l.y<200 && std::abs(l.jx)<1 && std::abs(l.jy)<1 &&
		std::abs(l.a)<.5 && l.b>1e-4 && l.b<1e5;
}
bool rigid(const double (&a)[3][3]) {
	for (int i=0;i<3;++i) for (int j=i;j<3;++j)
		if (!(std::abs(a[0][i]*a[0][j]+a[1][i]*a[1][j]+a[2][i]*a[2][j]-(i==j))<=2e-5)) return false;
	return a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1])-a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0])+
		a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0])>0;
}
// The camera behind a product of rotation and projection.
bool eye_of(const Row *r,Eye &e) {
	if (r[3][0]!=0 || r[3][1]!=0 || r[3][3]!=0 || !(r[3][2]>1e-4f && r[3][2]<1e5f)) return false;
	double forward[3]{r[0][3],r[1][3],r[2][3]},side[3]{r[0][0],r[1][0],r[2][0]},up[3]{r[0][1],r[1][1],r[2][1]};
	if (std::abs(dot3(forward,forward)-1)>2e-5) return false;
	auto &l=e.lens;
	l.jx=dot3(side,forward);
	l.jy=dot3(up,forward);
	l.a=r[0][2]*forward[0]+r[1][2]*forward[1]+r[2][2]*forward[2];
	l.b=r[3][2];
	for (int i=0;i<3;++i) {
		side[i]-=l.jx*forward[i];
		up[i]-=l.jy*forward[i];
	}
	l.x=std::sqrt(dot3(side,side));
	l.y=std::sqrt(dot3(up,up));
	if (!(l.x>.05 && l.x<200 && l.y>.05 && l.y<200) || std::abs(l.a)>=.5) return false;
	for (int i=0;i<3;++i) {
		e.axis[i][0]=side[i]/l.x;
		e.axis[i][1]=up[i]/l.y;
		e.axis[i][2]=forward[i];
	}
	return rigid(e.axis);
}
bool close(const Lens &a,const Lens &b,double by) {
	return std::abs(a.x-b.x)<=by*b.x && std::abs(a.y-b.y)<=by*b.y && std::abs(a.jx-b.jx)<=by &&
		std::abs(a.jy-b.jy)<=by && std::abs(a.b-b.b)<=by*b.b;
}
bool close(const Eye &a,const Eye &b,double by) {
	for (int i=0;i<3;++i) for (int j=0;j<3;++j) if (std::abs(a.axis[i][j]-b.axis[i][j])>by) return false;
	return true;
}
bool rotation_at(const Row *r,Eye &e,bool turned) {
	for (int i=0;i<3;++i) {
		if (r[i][3]!=0 || r[3][i]!=0) return false;
		for (int j=0;j<3;++j) e.axis[i][j]=turned?r[j][i]:r[i][j];
	}
	return r[3][3]==1 && rigid(e.axis);
}

// What one set of constants says.
struct Reading {
	unsigned score{};
	View view;
	bool turned{},moved{};
	std::vector<uint64_t> hit,sure;
};

// Whether a match says anything: zeros and unit axes are found everywhere.
bool telling(const Sized &m) {
	bool odd=false;
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) {
		const double a=std::abs(m.v[i][j]);
		odd|=a>1e-5 && std::abs(a-1)>1e-5;
	}
	return odd;
}
bool telling(Field f,const double (&v)[4]) {
	if (f==Field::CameraMovement) return std::abs(v[0])+std::abs(v[1])+std::abs(v[2])>.05;
	if (shape_of(f)!=Shape::Vector) return true;
	const int zeros=(std::abs(v[0])<1e-5)+(std::abs(v[1])<1e-5)+(std::abs(v[2])<1e-5);
	return zeros<2;
}

// Counts what a pair of cameras explains.
void explain(const Row *rows,size_t count,const View &view,Reading &out) {
	std::vector<uint64_t> hit(count),sure(count);
	const auto products=std::make_unique<Fields<Sized>>(view);
	for (size_t i=0;i<fieldCount;++i) {
		const auto f=Field(i);
		if (!view.rect[0] && (f==Field::SVPositionToTranslatedWorld || f==Field::SVPositionToWorld)) continue;
		if (shape_of(f)==Shape::Matrix) {
			const auto &m=products->at(f);
			const bool says=telling(m);
			for (size_t r=0;r+4<=count;++r) if (agrees(rows[r][0],m.v[0][0],m.s[0][0]) && matches(rows+r,m)) {
				hit[r]|=bit(f);
				if (says) sure[r]|=bit(f);
			}
			continue;
		}
		double v[4]{},size[4]{};
		small_field(f,view,v,size);
		const bool says=telling(f,v);
		for (size_t r=0;r<count;++r) if (matches_small(rows[r],f,view)) {
			hit[r]|=bit(f);
			if (says) sure[r]|=bit(f);
		}
	}
	// Places rather than meanings: two cameras in one have every meaning twice.
	out.score=unsigned(std::count_if(sure.begin(),sure.end(),[](uint64_t x) {return x!=0;}));
	out.view=view;
	out.hit=std::move(hit);
	out.sure=std::move(sure);
}

// The projection from pixels, if r is the way from pixels to the world.
bool rect_of(const Row *r,const Eye &e,double (&rect)[4]) {
	const auto &l=e.lens;
	if (r[0][3]!=0 || r[1][3]!=0 || std::abs(r[2][3]*l.b-1)>1e-5 || std::abs(r[3][3]*l.b+l.a)>1e-5) return false;
	Sized m;
	double v[4][4];
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) v[i][j]=r[i][j];
	set(m,v);
	const auto p=m*(turn<Sized>(e)*projection<Sized>(l,l.jx,l.jy));
	auto is=[&](int i,int j,double want) {return std::abs(p.v[i][j]-want)<=1e-5*(p.s[i][j]+std::abs(want))+1e-9;};
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) {
		if ((i==j && i<2) || (i==3 && j<2)) continue;
		if (!is(i,j,i==j)) return false;
	}
	const double w=2/p.v[0][0],h=-2/p.v[1][1];
	if (!(w>=16 && w<=32768 && h>=16 && h<=32768)) return false;
	// Views are whole pixels; the offsets are exact sums of the scales.
	const double width=std::round(w),height=std::round(h);
	if (std::abs(w-width)>width*1e-4 || std::abs(h-height)>height*1e-4) return false;
	const double x=std::round((-1-p.v[3][0])*width/2),y=std::round((p.v[3][1]-1)*height/2);
	if (x<0 || y<0) return false;
	rect[0]=2/width;
	rect[1]=-2/height;
	rect[2]=-1-2*x/width;
	rect[3]=1+2*y/height;
	return true;
}

bool analyse(const Row *rows,size_t count,Reading &out) {
	out.score=0;
	out.turned=out.moved=false;
	std::vector<Lens> lenses;
	std::vector<Eye> eyes; // rotations and lenses without a place
	auto known=[](const auto &list,const auto &x,auto equal) {
		return std::find_if(list.begin(),list.end(),[&](const auto &y) {return equal(x,y);});
	};
	for (size_t r=0;r+4<=count;++r) {
		Lens l;
		if (lens_at(rows+r,l) && known(lenses,l,[](auto &a,auto &b) {return !std::memcmp(&a,&b,sizeof a);})==lenses.end() &&
			lenses.size()<8) lenses.push_back(l);
	}
	if (lenses.empty()) return false;
	std::vector<Eye> turns;
	for (size_t r=0;r+4<=count;++r) {
		Eye e;
		Lens l;
		if (rows[r+3][3]!=0 && rows[r+3][3]!=1) continue;
		if (rows[r+3][3]==1) {
			if (rotation_at(rows+r,e,false) && turns.size()<16) turns.push_back(e);
			continue;
		}
		if (lens_at(rows+r,l) || !eye_of(rows+r,e)) continue;
		// Only with a projection of its own in the constants, whose exact numbers count.
		const auto own=known(lenses,e.lens,[](auto &a,auto &b) {return close(a,b,2e-5);});
		if (own==lenses.end()) continue;
		e.lens=*own;
		if (known(eyes,e,[](auto &a,auto &b) {return close(a,b,1e-7) && !std::memcmp(&a.lens,&b.lens,sizeof a.lens);})==eyes.end() &&
			eyes.size()<6) eyes.push_back(e);
	}
	for (auto &e:eyes) for (const auto &t:turns) if (close(e,t,4e-6)) {
		std::memcpy(e.axis,t.axis,sizeof e.axis);
		break;
	}
	// Places: a row p for which world * T(p) * view * projection is somewhere.
	std::vector<Eye> placed;
	for (const auto &e:eyes) {
		const auto t=turn<Sized>(e)*projection<Sized>(e.lens,e.lens.jx,e.lens.jy);
		for (size_t r=0;r+4<=count;++r) {
			if (!agrees(rows[r][0],t.v[0][0],t.s[0][0])) continue;
			bool alike=true;
			for (int i=0;i<3 && alike;++i) for (int j=0;j<4;++j) alike=alike && agrees(rows[r+i][j],t.v[i][j],t.s[i][j]);
			if (!alike || rows[r+3][3]==0) continue;
			for (size_t q=0;q<count;++q) {
				const double p[3]{rows[q][0],rows[q][1],rows[q][2]};
				if (!(std::abs(p[0])+std::abs(p[1])+std::abs(p[2])>1) || !std::isfinite(p[0]+p[1]+p[2])) continue;
				const auto w=moved_before(t,p);
				bool fits=true;
				for (int j=0;j<4;++j) fits=fits && agrees(rows[r+3][j],w.v[3][j],w.s[3][j]);
				if (!fits) continue;
				Eye at=e;
				for (int i=0;i<3;++i) at.at[i]=-p[i];
				// The game states the camera's place as well as its opposite.
				const auto stated=std::any_of(rows,rows+count,[&](const Row &row) {
					return row[0]==at.at[0] && row[1]==at.at[1] && row[2]==at.at[2];
				});
				if (stated && placed.size()<6 && known(placed,at,[](auto &a,auto &b) {return !std::memcmp(&a,&b,sizeof a);})==placed.end())
					placed.push_back(at);
			}
		}
	}
	if (placed.empty()) return false;
	// Every pair as the present and the previous camera.
	std::vector<View> views;
	for (const auto &now:placed) {
		View v;
		v.now=now;
		for (size_t r=0;r+4<=count;++r) if (rect_of(rows+r,now,v.rect)) break;
		v.plainX=now.lens.jx;
		v.plainY=now.lens.jy;
		for (const auto &l:lenses)
			if (l.x==now.lens.x && l.y==now.lens.y && std::abs(l.jx)+std::abs(l.jy)<std::abs(v.plainX)+std::abs(v.plainY)) {
				v.plainX=l.jx;
				v.plainY=l.jy;
			}
		for (const auto &e:placed) {
			v.before=e;
			views.push_back(v);
		}
	}
	unsigned best=0,second=0;
	for (const auto &v:views) {
		Reading one;
		explain(rows,count,v,one);
		if (one.score>best) {
			second=best;
			best=one.score;
			out.hit=std::move(one.hit);
			out.sure=std::move(one.sure);
			out.view=v;
			out.score=best;
		} else second=std::max(second,one.score);
	}
	// Two different answers of the same worth are no answer.
	if (views.size()>1 && second==best) {
		out.score=0;
		return false;
	}
	const auto &v=out.view;
	for (int i=0;i<3;++i) {
		// More than the last digit of a float.
		out.moved|=std::abs(v.now.at[i]-v.before.at[i])>.05+4e-7*std::abs(v.now.at[i]);
		for (int j=0;j<3;++j) out.turned|=std::abs(v.now.axis[i][j]-v.before.axis[i][j])>1e-4;
	}
	return out.score>0;
}

// Without these the picture or its motion vectors would fall apart.
constexpr Field required[]={
	Field::TranslatedWorldToClip,Field::WorldToClip,Field::TranslatedWorldToView,Field::ViewToTranslatedWorld,Field::ViewToClip,
	Field::ClipToTranslatedWorld,Field::SVPositionToTranslatedWorld,Field::WorldCameraOrigin,Field::PreViewTranslation,
	Field::PrevViewToClip,Field::PrevTranslatedWorldToClip,Field::PrevTranslatedWorldToView,Field::PrevPreViewTranslation,
	Field::ClipToPrevClip,
};
}

const char *name_of(Field field) {return field<Field::Count?fieldNames[size_t(field)]:"nothing";}

bool looks_like_view(const Row *rows,size_t count) {
	Lens l;
	for (size_t r=0;r+4<=count;++r) if (rows[r+2][3]==1 && lens_at(rows+r,l)) return true;
	return false;
}

struct Learner::Data {
	size_t count{};
	Reading best;
	bool offered{};
	unsigned frames{},turned{},moved{},top{};
	// Per row and field: frames that agree, and those among them that say something.
	std::vector<uint16_t> hits,sure;
	// The constants themselves, of this frame and of the one learnt from before,
	// and how often a row changed while the camera moved.
	std::vector<std::array<float,4>> rows,older;
	std::vector<uint16_t> changed;
	unsigned moves{};
	std::string missing,others;
	std::optional<Layout> layout;
	void resolve();
	void compare();
};
Learner::Learner() : data(std::make_unique<Data>()) {}
Learner::~Learner()=default;
void Learner::reset() {data=std::make_unique<Data>();}
const Layout *Learner::layout() const {return data->layout?&*data->layout:nullptr;}
Learner::Progress Learner::progress() const {return {data->frames,data->turned,data->moved,data->missing,data->others};}

unsigned Learner::offer(const Row *rows,size_t count) {
	count=std::min(count,maxRows);
	Reading trial;
	if (data->layout || !analyse(rows,count,trial)) return 0;
	const auto score=trial.score;
	if (data->count && data->count!=count) {
		// Another size: a copy, or the real thing after something that only resembled it.
		if (score<=data->top+3) return score;
		reset();
	}
	auto &d=*data;
	d.top=std::max(d.top,score);
	if (!d.count) {
		d.count=count;
		d.hits.assign(count*fieldCount,0);
		d.sure.assign(count*fieldCount,0);
		d.changed.assign(count,0);
	}
	if (!d.offered || score>d.best.score) {
		d.best=std::move(trial);
		d.rows.resize(count);
		std::memcpy(d.rows.data(),rows,count*16);
	}
	d.offered=true;
	return score;
}

void Learner::commit() {
	auto &d=*data;
	if (!d.offered || d.layout) return;
	d.offered=false;
	if (d.frames==0xffff) return;
	++d.frames;
	d.turned+=d.best.turned;
	d.moved+=d.best.moved;
	for (size_t r=0;r<d.count;++r) {
		for (uint64_t left=d.best.hit[r];left;left&=left-1) ++d.hits[r*fieldCount+size_t(std::countr_zero(left))];
		for (uint64_t left=d.best.sure[r];left;left&=left-1) ++d.sure[r*fieldCount+size_t(std::countr_zero(left))];
	}
	d.compare();
	if (d.frames>=6 && d.turned>=2 && d.moved>=2) d.resolve();
	else d.missing=d.frames<6?"more frames":d.turned<2?"a turn of the camera":"a step of the camera";
}

void Learner::Data::compare() {
	if (older.size()==rows.size() && (best.turned || best.moved)) {
		++moves;
		for (size_t r=0;r<rows.size();++r) changed[r]+=std::memcmp(&rows[r],&older[r],16)!=0;
	}
	std::swap(older,rows);
}

void Learner::Data::resolve() {
	Layout out;
	std::vector<uint64_t> choices(count);
	auto gather=[&](size_t r,bool matrices) {
		unsigned most=0;
		uint64_t set{};
		for (size_t f=0;f<fieldCount;++f) {
			const unsigned n=hits[r*fieldCount+f];
			if (sure[r*fieldCount+f]<2 || (shape_of(Field(f))==Shape::Matrix)!=matrices || n<most) continue;
			if (n>most) set=0;
			most=n;
			set|=1ull<<f;
		}
		return most*10>=frames*9?set:0;
	};
	// Matrices first: a row of a rotation is one of the camera's directions too.
	std::vector<char> taken(count);
	for (size_t r=0;r+4<=count;++r) if (!taken[r] && (choices[r]=gather(r,true)))
		for (size_t i=0;i<4;++i) taken[r+i]=1;
	for (size_t r=0;r<count;++r) if (!taken[r]) choices[r]=gather(r,false);
	// Fields that never differed are told apart by Unreal's order. The ones it
	// does not have itself only count where nothing else fits.
	constexpr uint64_t known=(bit(Field::CameraMovement)<<1)-1;
	constexpr uint64_t second=bit(Field::FieldOfViewHigh)|bit(Field::PrevFieldOfViewHigh);
	size_t last=0;
	for (size_t r=0;r<count;++r) for (const auto set:{choices[r]&~second,choices[r]&second}) if (set) {
		const uint64_t own=set&known?set&known:set,onwards=own&(~0ull<<last);
		const auto f=size_t(onwards?std::countr_zero(onwards):63-std::countl_zero(own));
		const uint16_t height=shape_of(Field(f))==Shape::Matrix?4:1;
		out.slots.push_back({uint16_t(r),height,Field(f)});
		if (out.places[f]<0) out.places[f]=int16_t(r);
		out.rows=std::max(out.rows,r+height);
		if (known>>f&1) last=f;
	}
	for (size_t r=0;r<count;++r) for (uint64_t left=choices[r];left;left&=left-1)
		if (auto &place=out.places[size_t(std::countr_zero(left))];place<0) place=int16_t(r);
	missing.clear();
	for (const auto f:required) if (!out.has(f)) {
		if (!missing.empty()) missing+=", ";
		missing+=name_of(f);
	}
	if (!missing.empty()) return;
	others.clear();
	for (size_t r=0;r+4<=count;++r) {
		const auto *m=&older[r];
		// Turns, projections and their inverses have zeros in these places. What
		// else changes all the time, clocks and lights, does not.
		const bool shaped=(m[0][3]==0 && m[1][3]==0 && (m[2][3]!=0 || m[3][3]==1)) || (m[3][0]==0 && m[3][1]==0 && m[3][3]==0 && m[3][2]!=0);
		bool follows=shaped;
		for (size_t i=0;i<4;++i) follows=follows && !taken[r+i] && !choices[r+i] &&
			std::abs(m[i][0])+std::abs(m[i][1])+std::abs(m[i][2])>0 && (i==3 || changed[r+i]*10u>=moves*9);
		if (!follows) continue;
		others+=(others.empty()?"":" ")+std::to_string(r);
		r+=3;
	}
	layout=std::move(out);
}

bool same(const Eye &a,const Eye &b) {
	const auto &l=a.lens,&m=b.lens;
	return !std::memcmp(a.axis,b.axis,sizeof a.axis) && !std::memcmp(a.at,b.at,sizeof a.at) &&
		l.x==m.x && l.y==m.y && l.jx==m.jx && l.jy==m.jy && l.a==m.a && l.b==m.b;
}

bool read(const Layout &layout,const Row *rows,size_t count,View &out,Field *odd) {
	auto fail=[&](Field f) {
		if (odd) *odd=f;
		return false;
	};
	if (count<layout.rows) return fail(Field::Count);
	auto at=[&](Field f) {return rows+layout.row_of(f);};
	if (!lens_at(at(Field::ViewToClip),out.now.lens)) return fail(Field::ViewToClip);
	if (!rotation_at(at(Field::TranslatedWorldToView),out.now,false)) return fail(Field::TranslatedWorldToView);
	if (!lens_at(at(Field::PrevViewToClip),out.before.lens)) return fail(Field::PrevViewToClip);
	if (!rotation_at(at(Field::PrevTranslatedWorldToView),out.before,false)) return fail(Field::PrevTranslatedWorldToView);
	const auto &p=*at(Field::PreViewTranslation),&q=*at(Field::PrevPreViewTranslation);
	for (int i=0;i<3;++i) {
		if (!std::isfinite(p[i]) || !std::isfinite(q[i])) return fail(Field::PreViewTranslation);
		out.now.at[i]=-p[i];
		out.before.at[i]=-q[i];
	}
	Lens plain=out.now.lens;
	if (layout.has(Field::ViewToClipNoAA) && !lens_at(at(Field::ViewToClipNoAA),plain)) return fail(Field::ViewToClipNoAA);
	out.plainX=plain.jx;
	out.plainY=plain.jy;
	if (!rect_of(at(Field::SVPositionToTranslatedWorld),out.now,out.rect)) return fail(Field::SVPositionToTranslatedWorld);
	Fields<Sized> products(out);
	for (const auto &s:layout.slots) {
		const bool fits=shape_of(s.field)==Shape::Matrix?matches(rows+s.row,products.at(s.field)):matches_small(rows[s.row],s.field,out);
		if (!fits) return fail(s.field);
	}
	return true;
}

void write(const Layout &layout,Row *rows,const View &game,const View &shown) {
	Fields<Mat> products(shown);
	for (const auto &s:layout.slots) {
		auto *r=rows+s.row;
		const auto shape=shape_of(s.field);
		if (shape==Shape::Matrix) {
			const auto &m=products.at(s.field);
			for (int i=0;i<4;++i) for (int j=0;j<4;++j) r[i][j]=float(m.v[i][j]);
		} else if (shape==Shape::Four) {
			const float x=float(game.now.lens.x/shown.now.lens.x),y=float(game.now.lens.y/shown.now.lens.y);
			r[0][0]*=x;
			r[0][1]*=y;
			r[0][2]*=x;
			r[0][3]*=y;
		} else {
			double v[4]{},size[4]{};
			small_field(s.field,shown,v,size);
			const int first=shape==Shape::High?2:0,last=shape==Shape::Vector?3:first+2;
			for (int i=first;i<last;++i) r[0][i]=float(v[i]);
		}
	}
}

namespace {
constexpr double square=1.5e-3;
// The same for a way that ends in a perspective of its own: depth and its
// divisor run along one direction, and the two axes across it are at right
// angles once they are cleared of it.
bool pointed(const double (&m)[3][4]) {
	double d=0,z=0,both=0,x=0,y=0,across=0,xx=0,yy=0;
	for (int i=0;i<3;++i) {
		d+=m[i][3]*m[i][3];
		z+=m[i][2]*m[i][2];
		both+=m[i][2]*m[i][3];
		x+=m[i][0]*m[i][3];
		y+=m[i][1]*m[i][3];
	}
	if (!(d>0 && z>0 && both*both>=d*z*(1-square*square))) return false;
	for (int i=0;i<3;++i) {
		const double a=m[i][0]-x/d*m[i][3],b=m[i][1]-y/d*m[i][3];
		xx+=a*a;
		yy+=b*b;
		across+=a*b;
	}
	const double ratio=std::sqrt(xx>yy?xx/yy:yy/xx);
	return xx>0 && yy>0 && std::abs(across)<=square*std::sqrt(xx*yy) && ratio<8.1 && std::abs(ratio-std::round(ratio))<=square*ratio;
}
// Whether the columns of m, led back by the inverse of the lens, are at right
// angles: then the way beyond the camera is a turn and a scale per axis.
bool straight(const double (&m)[3][3],double (&size)[3]) {
	for (int j=0;j<3;++j) size[j]=std::sqrt(m[0][j]*m[0][j]+m[1][j]*m[1][j]+m[2][j]*m[2][j]);
	if (!(size[0]>0 && size[1]>0 && size[2]>0)) return false;
	for (int i=0;i<3;++i) for (int j=i+1;j<3;++j)
		if (!(std::abs(m[0][i]*m[0][j]+m[1][i]*m[1][j]+m[2][i]*m[2][j])<=square*size[i]*size[j])) return false;
	return true;
}
void lower(const double (&q)[3][3],const double (&m)[3][3],double (&out)[3][3]) {
	for (int j=0;j<3;++j) {
		out[0][j]=q[0][0]*m[0][j];
		out[1][j]=q[1][1]*m[1][j];
		out[2][j]=q[2][0]*m[0][j]+q[2][1]*m[1][j]+m[2][j];
	}
}
}

void Carrier::set(const View &g,const View &s) {
	game=g;
	shown=s;
	const auto &l=g.now.lens;
	const double step[3]{s.now.at[0]-g.now.at[0],s.now.at[1]-g.now.at[1],s.now.at[2]-g.now.at[2]};
	// From the shown camera's clip space through the world into the game's.
	const auto out=unprojection<Mat>(s.now.lens,s.now.lens.jx,s.now.lens.jy)*unturn<Mat>(s.now);
	const auto in=turn<Mat>(g.now)*projection<Mat>(l,l.jx,l.jy);
	Mat unpixel,unscreened;
	const auto &r=g.rect;
	Camera::set(unpixel,{{1/r[0],0,0,0},{0,1/r[1],0,0},{0,0,1,0},{-r[2]/r[0],-r[3]/r[1],0,1}});
	Camera::set(unscreened,{{1,0,0,0},{0,1,0,0},{0,0,0,1/l.b},{0,0,1,-l.a/l.b}});
	for (const bool still:{false,true}) {
		const auto across=still?out*in:moved_after(out,step)*in;
		std::memcpy(clip[still],across.v,sizeof clip[still]);
		std::memcpy(pixel[still],(pixels<Mat>(r)*across*unpixel).v,sizeof pixel[still]);
		std::memcpy(screen[still],(unscreen<Mat>(s.now.lens)*across*unscreened).v,sizeof screen[still]);
	}
	const double lens[3][3]{{l.x,0,0},{0,l.y,0},{l.jx,l.jy,1}};
	std::memcpy(fromScreen,lens,sizeof lens);
	std::memcpy(fromClip,lens,sizeof lens);
	const double pixelLens[3][3]{{l.x/r[0],0,0},{0,l.y/r[1],0},{(l.jx-r[2])/r[0],(l.jy-r[3])/r[1],1}};
	std::memcpy(fromPixel,pixelLens,sizeof pixelLens);
	depth=1/l.b;
	offset=-l.a/l.b;
	auto forward=[](const Eye &e,double (&out)[4][4]) {
		std::memcpy(out,(turn<Mat>(e)*projection<Mat>(e.lens,e.lens.jx,e.lens.jy)).v,sizeof out);
	};
	forward(g.now,forwards);
	forward(s.now,forwardsNew);
	forward(g.before,backwards);
	forward(s.before,backwardsNew);
	ready=true;
}

unsigned Carrier::apply(Row *rows,size_t count) const {
	unsigned changed=0;
	auto lead=[&](Row *r,const double (&by)[4][4]) {
		double m[4][4];
		for (int i=0;i<4;++i) for (int j=0;j<4;++j) m[i][j]=r[i][j];
		double out[4][4];
		times(by,m,out);
		for (int i=0;i<4;++i) for (int j=0;j<4;++j) r[i][j]=float(out[i][j]);
		++changed;
	};
	// World to clip space, from the world itself or from a place of the pass's own.
	auto project=[&](Row *r,const double (&old)[4][4],const double (&now)[4][4],const Eye &e,const Eye &to) {
		// Anti-aliasing may be left out. It shears the picture by less than a pixel.
		for (int i=0;i<3;++i) {
			if (std::abs(r[i][3]-old[i][3])>4e-6 || std::abs(r[i][2]-old[i][2])>4e-6) return false;
			for (int j=0;j<2;++j) if (std::abs(r[i][j]-old[i][j])>4e-6*e.lens.y+(e.lens.jx || e.lens.jy?2e-3:0)) return false;
		}
		const auto &l=e.lens;
		// How the anti-aliasing of this matrix differs.
		double dx=0,dy=0;
		for (int i=0;i<3;++i) {
			dx+=(r[i][0]-old[i][0])*e.axis[i][2];
			dy+=(r[i][1]-old[i][1])*e.axis[i][2];
		}
		if (std::abs(dx)<1e-6) dx=0;
		if (std::abs(dy)<1e-6) dy=0;
		const double z=r[3][3],x=(r[3][0]-z*(l.jx+dx))/l.x,y=(r[3][1]-z*(l.jy+dy))/l.y;
		double q[3];
		double reach=0,off=0;
		for (int i=0;i<3;++i) {
			q[i]=x*e.axis[i][0]+y*e.axis[i][1]+z*e.axis[i][2];
			reach=std::max(reach,std::abs(e.at[i]));
			off=std::max(off,std::abs(q[i]+e.at[i]));
		}
		const double size=std::abs(q[0])+std::abs(q[1])+std::abs(q[2]);
		for (int i=0;i<3;++i) q[i]=size<1e-3?0:off<=4e-6*reach+.01?-to.at[i]:q[i]+e.at[i]-to.at[i];
		double m[4][4];
		std::memcpy(m,now,sizeof m);
		for (int i=0;i<4;++i) {
			m[i][0]+=dx*m[i][3];
			m[i][1]+=dy*m[i][3];
		}
		before(m,q);
		for (int i=0;i<4;++i) for (int j=0;j<4;++j) r[i][j]=float(m[i][j]);
		++changed;
		return true;
	};
	for (size_t i=0;i+4<=count;++i) {
		auto *r=rows+i;
		if (r[0][3]!=0 || r[1][3]!=0) {
			if (std::abs(r[0][3]-forwards[0][3])<4e-6) {
				if (project(r,forwards,forwardsNew,game.now,shown.now)) i+=3;
				continue;
			}
			if (std::abs(r[0][3]-backwards[0][3])<4e-6 && project(r,backwards,backwardsNew,game.before,shown.before)) {
				i+=3;
				continue;
			}
			// The shadow map of a lamp. First the cheap part: two parallel columns.
			const double p=double(r[0][2])*r[1][3],q=double(r[1][2])*r[0][3];
			if ((p==0 && q==0) || std::abs(p-q)>1e-3*(std::abs(p)+std::abs(q))) continue;
			double m[3][4],led[3][4];
			bool full=true;
			for (int x=0;x<3;++x) for (int y=0;y<4;++y) full=full && (m[x][y]=r[x][y])!=0;
			// Switches and unit axes line up by chance.
			if (!full) continue;
			for (int y=0;y<4;++y) {
				led[0][y]=fromScreen[0][0]*m[0][y];
				led[1][y]=fromScreen[1][1]*m[1][y];
				led[2][y]=fromScreen[2][0]*m[0][y]+fromScreen[2][1]*m[1][y]+m[2][y];
			}
			if (pointed(led) && !pointed(m)) {
				lead(r,screen[0]);
				i+=3;
			}
			continue;
		}
		double back[3][3],size[3];
		// Whatever has its origin in the camera itself goes where the camera goes.
		auto still=[&](const float *t,double scale) {
			return std::abs(t[0])+std::abs(t[1])+std::abs(t[2])<=1e-3*scale;
		};
		if (std::abs(r[2][3])<1e-6 && std::abs(r[3][3]-1)<1e-5) {
			const double m[3][3]{{r[0][0],r[0][1],r[0][2]},{r[1][0],r[1][1],r[1][2]},{r[2][0],r[2][1],r[2][2]}};
			// The place of an object, or of a window, has no lens in it.
			if (straight(m,size)) continue;
			lower(fromScreen,m,back);
			if (!straight(back,size)) continue;
			// A shadow covers a square, in an atlas of a simple ratio.
			const double ratio=size[0]>size[1]?size[0]/size[1]:size[1]/size[0];
			if (ratio>8.1 || std::abs(ratio-std::round(ratio))>square*ratio) continue;
			lead(r,screen[still(r[3],size[0])]);
			i+=3;
			continue;
		}
		if (std::abs(r[2][3]-depth)>1e-5*depth || std::abs(r[3][3]-offset)>1e-5*depth) continue;
		double m[3][3];
		const double a=game.now.lens.a;
		for (int j=0;j<3;++j) {
			m[0][j]=r[0][j];
			m[1][j]=r[1][j];
			m[2][j]=r[3][j]+a*r[2][j];
		}
		lower(fromPixel,m,back);
		if (straight(back,size)) {
			lead(r,pixel[still(r[2],size[0]*depth)]);
			i+=3;
			continue;
		}
		lower(fromClip,m,back);
		if (straight(back,size)) {
			lead(r,clip[still(r[2],size[0]*depth)]);
			i+=3;
		}
	}
	return changed;
}
}
