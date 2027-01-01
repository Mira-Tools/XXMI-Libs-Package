#pragma once
#include "../../DirectX11/Mira/CameraView.h"
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <vector>

// Makes up View constants the way Unreal Engine 4.26 fills them, in single
// precision and with its order of operations, for tests without a game.
namespace unreal {
using Mira::Camera::Field;
using Row=Mira::Camera::Row;
using Rng=std::mt19937_64;
inline double uniform(Rng &r,double low,double high) {return std::uniform_real_distribution<double>(low,high)(r);}

struct Mat {float v[4][4];};
inline Mat operator*(const Mat &a,const Mat &b) {
	Mat r;
	for (int i=0;i<4;++i) for (int j=0;j<4;++j)
		r.v[i][j]=a.v[i][0]*b.v[0][j]+a.v[i][1]*b.v[1][j]+a.v[i][2]*b.v[2][j]+a.v[i][3]*b.v[3][j];
	return r;
}
inline Mat move(float x,float y,float z) {return {{{1,0,0,0},{0,1,0,0},{0,0,1,0},{x,y,z,1}}};}
inline Mat transposed(const Mat &m) {
	Mat r;
	for (int i=0;i<4;++i) for (int j=0;j<4;++j) r.v[i][j]=m.v[j][i];
	return r;
}
// The inverse for the usual projection, as InvertProjectionMatrix has it.
inline Mat unproject(const Mat &p) {
	const double a=p.v[0][0],b=p.v[1][1],c=p.v[2][2],d=p.v[3][2],s=p.v[2][0],t=p.v[2][1];
	return {{{float(1/a),0,0,0},{0,float(1/b),0,0},{0,0,0,float(1/d)},{float(-s/a),float(-t/b),1,float(-c/d)}}};
}

struct Camera {
	// Degrees, centimetres.
	double yaw{},pitch{},roll{};
	float at[3]{};
	double horizontal=75; // degrees
	int width=2560,height=1440;
	float nearPlane=10,jx{},jy{};
	Mat view() const {
		constexpr double rad=3.14159265358979323846/180;
		const float sp=float(std::sin(pitch*rad)),cp=float(std::cos(pitch*rad)),sy=float(std::sin(yaw*rad)),cy=float(std::cos(yaw*rad)),
			sr=float(std::sin(roll*rad)),cr=float(std::cos(roll*rad));
		const float f[3]{cp*cy,cp*sy,sp},r[3]{sr*sp*cy-cr*sy,sr*sp*sy+cr*cy,-sr*cp},u[3]{-(cr*sp*cy+sr*sy),cy*sr-cr*sp*sy,cr*cp};
		return {{{r[0],u[0],f[0],0},{r[1],u[1],f[1],0},{r[2],u[2],f[2],0},{0,0,0,1}}};
	}
	Mat lens(bool aa) const {
		const double t=std::tan(horizontal*3.14159265358979323846/360);
		return {{{float(1/t),0,0,0},{0,float(double(width)/height/t),0,0},{aa?jx:0,aa?jy:0,0,1},{0,0,nearPlane,0}}};
	}
};

struct Entry {std::string name;int rows;std::array<float,16> data;bool known;Field field;};
inline void add(std::vector<Entry> &out,Field f,const Mat &m) {
	Entry e{Mira::Camera::name_of(f),4,{},true,f};
	std::memcpy(e.data.data(),m.v,64);
	out.push_back(e);
}
inline void add(std::vector<Entry> &out,Field f,float x,float y,float z,float w=0) {
	out.push_back({Mira::Camera::name_of(f),1,{x,y,z,w},true,f});
}
inline void other(std::vector<Entry> &out,const char *name,float x,float y,float z,float w) {
	out.push_back({name,1,{x,y,z,w},false,Field::Count});
}
struct Products {
	Mat v,vt,p,n,pi,ni,twc,wc,ctw,cw;
	explicit Products(const Camera &c) {
		v=c.view();
		vt=transposed(v);
		p=c.lens(true);
		n=c.lens(false);
		pi=unproject(p);
		ni=unproject(n);
		twc=v*p;
		wc=(move(-c.at[0],-c.at[1],-c.at[2])*v)*p;
		ctw=pi*vt;
		cw=pi*(vt*move(c.at[0],c.at[1],c.at[2]));
	}
};
// The camera part of the View structure in Unreal's order, with the unrelated
// numbers in between that a game would have there.
// The game has a matrix of its own among the previous ones: one of the
// camera's products, or something else that moves with it.
enum class Extra {None,Product,Strange};
inline std::vector<Entry> view(const Camera &c,const Camera &b,int frame,Rng &rng,Extra extra=Extra::None) {
	std::vector<Entry> o;
	const Products now(c),old(b);
	const Mat screen{{{1,0,0,0},{0,1,0,0},{0,0,now.p.v[2][2],1},{0,0,now.p.v[3][2],0}}};
	const float iw=1.f/c.width,ih=1.f/c.height;
	const Mat pixels{{{2*iw,0,0,0},{0,-2*ih,0,0},{0,0,1,0},{-1,1,0,1}}};
	add(o,Field::TranslatedWorldToClip,now.twc);
	add(o,Field::WorldToClip,now.wc);
	add(o,Field::ClipToWorld,now.cw);
	add(o,Field::TranslatedWorldToView,now.v);
	add(o,Field::ViewToTranslatedWorld,now.vt);
	add(o,Field::TranslatedWorldToView,now.v);
	add(o,Field::ViewToTranslatedWorld,now.vt);
	add(o,Field::ViewToClip,now.p);
	add(o,Field::ViewToClipNoAA,now.n);
	add(o,Field::ClipToView,now.pi);
	add(o,Field::ClipToTranslatedWorld,now.ctw);
	add(o,Field::SVPositionToTranslatedWorld,pixels*now.ctw);
	add(o,Field::ScreenToWorld,screen*now.cw);
	add(o,Field::ScreenToTranslatedWorld,screen*now.ctw);
	const Mat one{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
	Entry identity{"MobileMultiviewShadowTransform",4,{},false,Field::Count};
	std::memcpy(identity.data.data(),one.v,64);
	o.push_back(identity);
	add(o,Field::ViewForward,now.v.v[0][2],now.v.v[1][2],now.v.v[2][2]);
	add(o,Field::ViewUp,now.v.v[0][1],now.v.v[1][1],now.v.v[2][1]);
	add(o,Field::ViewRight,now.v.v[0][0],now.v.v[1][0],now.v.v[2][0]);
	add(o,Field::ViewUp,now.v.v[0][1],now.v.v[1][1],now.v.v[2][1]);
	add(o,Field::ViewRight,now.v.v[0][0],now.v.v[1][0],now.v.v[2][0]);
	other(o,"InvDeviceZToWorldZTransform",0,0,1/c.nearPlane,-1e-8f);
	other(o,"ScreenPositionScaleBias",.5f,-.5f,.5f,.5f);
	add(o,Field::WorldCameraOrigin,c.at[0],c.at[1],c.at[2]);
	other(o,"TranslatedWorldCameraOrigin",0,0,0,0);
	add(o,Field::WorldCameraOrigin,c.at[0],c.at[1],c.at[2]);
	add(o,Field::PreViewTranslation,-c.at[0],-c.at[1],-c.at[2]);
	add(o,Field::PrevViewToClip,old.p);
	add(o,Field::PrevWorldToClip,old.wc);
	add(o,Field::PrevTranslatedWorldToClip,old.twc);
	add(o,Field::PrevViewToClip,old.p);
	add(o,Field::PrevClipToView,old.pi);
	add(o,Field::PrevTranslatedWorldToClip,old.twc);
	add(o,Field::PrevTranslatedWorldToView,old.v);
	add(o,Field::PrevViewToTranslatedWorld,old.vt);
	add(o,Field::PrevTranslatedWorldToView,old.v);
	add(o,Field::PrevViewToTranslatedWorld,old.vt);
	if (extra==Extra::Product) add(o,Field::PrevTranslatedWorldToClipNoAA,old.v*old.n);
	if (extra==Extra::Strange) {
		// A mirror in the camera: no product of what is known.
		auto m=now.v*now.p;
		for (auto &r:m.v) std::swap(r[0],r[1]);
		Entry e{"strange",4,{},false,Field::Count};
		std::memcpy(e.data.data(),m.v,64);
		o.push_back(e);
	}
	add(o,Field::PrevWorldCameraOrigin,b.at[0],b.at[1],b.at[2]);
	add(o,Field::PrevWorldCameraOrigin,b.at[0],b.at[1],b.at[2]);
	add(o,Field::PrevPreViewTranslation,-b.at[0],-b.at[1],-b.at[2]);
	add(o,Field::PrevClipToWorld,old.cw);
	add(o,Field::PrevScreenToTranslatedWorld,screen*old.ctw);
	if (extra!=Extra::None) other(o,"vector",float(uniform(rng,0,1)),0,0,1);
	const float d[3]{c.at[0]-b.at[0],c.at[1]-b.at[1],c.at[2]-b.at[2]};
	add(o,Field::ClipToPrevClip,(now.ni*now.vt)*((move(d[0],d[1],d[2])*old.v)*old.n));
	other(o,"TemporalAAJitter",c.jx,c.jy,b.jx,b.jy);
	other(o,"GlobalClippingPlane",0,0,0,0);
	o.push_back({"FieldOfViewWideAngles",1,{2*std::atan(1/now.p.v[0][0]),2*std::atan(1/now.p.v[1][1]),
		2*std::atan(1/old.p.v[0][0]),2*std::atan(1/old.p.v[1][1])},true,Field::FieldOfView});
	other(o,"ViewRectMin",0,0,0,0);
	const float w=float(c.width),h=float(c.height);
	other(o,"ViewSizeAndInvSize",w,h,iw,ih);
	other(o,"BufferSizeAndInvSize",w+8,h+8,1/(w+8),1/(h+8));
	other(o,"BufferBilinearUVMinMax",.5f/(w+8),.5f/(h+8),(w-.5f)/(w+8),(h-.5f)/(h+8));
	add(o,Field::ScreenToViewSpace,(w+8)*iw*2*now.pi.v[0][0],(h+8)*ih*-2*now.pi.v[1][1],-now.pi.v[0][0],now.pi.v[1][1]);
	auto f=[&](double low,double high) {return float(uniform(rng,low,high));};
	other(o,"PreExposure",1.f+f(0,.2),1,1,1);
	other(o,"DiffuseOverrideParameter",0,0,0,1);
	other(o,"PrevFrameGameTime",frame/60.f-1/60.f,frame/60.f-1/60.f,1,0);
	add(o,Field::CameraMovement,d[0],d[1],d[2],1);
	float number;
	const uint32_t bits=uint32_t(frame);
	std::memcpy(&number,&bits,4);
	other(o,"NearPlane",c.nearPlane,0,frame/60.f,frame/60.f);
	other(o,"FrameNumber",number,number,1/60.f,-.7f);
	for (int i=0;i<24;++i) other(o,"Tuning",f(0,1),f(-1,1),f(0,50000),f(0,1));
	other(o,"DirectionalLightDirection",f(-.6,.6),f(-.6,.6),.5f,0);
	add(o,Field::WorldCameraOrigin,c.at[0],c.at[1],c.at[2],0);
	Entry referential{"SkyViewLutReferential",4,{},false,Field::Count};
	Camera level=c;
	level.pitch=level.roll=0;
	std::memcpy(referential.data.data(),level.view().v,64);
	o.push_back(referential);
	for (int i=0;i<40;++i) other(o,"Lights",f(0,10),f(0,10),f(-5000,5000),f(0,1));
	return o;
}

// Entries laid out in the order given, numbers of no meaning in between.
struct Buffer {
	std::vector<std::array<float,4>> rows;
	std::vector<std::pair<int,Field>> truth;
	const Row *data() const {return reinterpret_cast<const Row *>(rows.data());}
	Row *data() {return reinterpret_cast<Row *>(rows.data());}
	int row_of(Field f) const {
		for (const auto &[r,x]:truth) if (x==f) return r;
		return -1;
	}
};
inline Buffer lay_out(const std::vector<Entry> &entries,const std::vector<int> &order,const std::vector<int> &gaps,size_t size,Rng &rng) {
	Buffer b;
	for (size_t i=0;i<order.size();++i) {
		for (int g=0;g<gaps[i];++g)
			b.rows.push_back({float(uniform(rng,-1,1)),float(uniform(rng,0,3)),float(uniform(rng,-1e3,1e3)),float(uniform(rng,0,1))});
		const auto &e=entries[size_t(order[i])];
		if (e.known) b.truth.push_back({int(b.rows.size()),e.field});
		for (int r=0;r<e.rows;++r) b.rows.push_back({e.data[r*4],e.data[r*4+1],e.data[r*4+2],e.data[r*4+3]});
	}
	if (b.rows.size()<size) b.rows.resize(size);
	return b;
}
inline float halton(int i,int base) {
	float f=1,r=0;
	for (;i;i/=base) r+=(f/=float(base))*float(i%base);
	return r;
}
// The offset of frame i in a sequence of eight.
inline void jitter(Camera &c,int i,bool on) {
	c.jx=on?(halton(i%8+1,2)-.5f)*2/c.width:0;
	c.jy=on?(halton(i%8+1,3)-.5f)*-2/c.height:0;
}
}
