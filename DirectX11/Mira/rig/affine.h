#pragma once
#include "../motion/vector_math.h"
#include <cstdint>
#include <xmmintrin.h>

// Bone matrices as the game's vertex shaders read them: three rows of four, p' = M (p,1).
namespace mira::rig {
using math::Quat;
using math::Vec3;
struct alignas(16) Affine {
    float m[12]={1,0,0,0, 0,1,0,0, 0,0,1,0};
};
static_assert(sizeof(Affine)==48);

inline Affine load(const float *rows) {
    Affine a;
    for (int i=0;i<3;++i) _mm_store_ps(a.m+4*i,_mm_loadu_ps(rows+4*i));
    return a;
}
// a after b.
inline Affine mul(const Affine &a,const Affine &b) {
    const __m128 r0=_mm_load_ps(b.m),r1=_mm_load_ps(b.m+4),r2=_mm_load_ps(b.m+8);
    const __m128 last=_mm_castsi128_ps(_mm_set_epi32(-1,0,0,0));
    Affine o;
    for (int i=0;i<3;++i) {
        const __m128 row=_mm_load_ps(a.m+4*i);
        __m128 v=_mm_mul_ps(_mm_shuffle_ps(row,row,0x00),r0);
        v=_mm_add_ps(v,_mm_mul_ps(_mm_shuffle_ps(row,row,0x55),r1));
        v=_mm_add_ps(v,_mm_mul_ps(_mm_shuffle_ps(row,row,0xaa),r2));
        _mm_store_ps(o.m+4*i,_mm_add_ps(v,_mm_and_ps(row,last)));
    }
    return o;
}
inline Vec3 transform(const Affine &a,Vec3 p) {
    const auto *m=a.m;
    return {m[0]*p.x+m[1]*p.y+m[2]*p.z+m[3],m[4]*p.x+m[5]*p.y+m[6]*p.z+m[7],m[8]*p.x+m[9]*p.y+m[10]*p.z+m[11]};
}
inline Vec3 turn(const Affine &a,Vec3 v) {
    const auto *m=a.m;
    return {m[0]*v.x+m[1]*v.y+m[2]*v.z,m[4]*v.x+m[5]*v.y+m[6]*v.z,m[8]*v.x+m[9]*v.y+m[10]*v.z};
}
inline float determinant(const Affine &a) {
    const auto *m=a.m;
    return m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
}
// False for a bone the game hides by scaling it to nothing.
inline bool invert(const Affine &a,Affine &o) {
    const auto *m=a.m;
    const float d=determinant(a);
    if (!(std::abs(d)>1e-6f)) return false;
    const float k=1/d;
    o.m[0]=(m[5]*m[10]-m[6]*m[9])*k;o.m[1]=(m[2]*m[9]-m[1]*m[10])*k;o.m[2]=(m[1]*m[6]-m[2]*m[5])*k;
    o.m[4]=(m[6]*m[8]-m[4]*m[10])*k;o.m[5]=(m[0]*m[10]-m[2]*m[8])*k;o.m[6]=(m[2]*m[4]-m[0]*m[6])*k;
    o.m[8]=(m[4]*m[9]-m[5]*m[8])*k;o.m[9]=(m[1]*m[8]-m[0]*m[9])*k;o.m[10]=(m[0]*m[5]-m[1]*m[4])*k;
    const auto t=turn(o,{m[3],m[7],m[11]});
    o.m[3]=-t.x;o.m[7]=-t.y;o.m[11]=-t.z;
    return true;
}
// Turns about `from` and carries it to `to`.
inline Affine placed(Quat q,Vec3 from,Vec3 to) {
    const float x=q.x,y=q.y,z=q.z,w=q.w;
    Affine a;
    a.m[0]=1-2*(y*y+z*z);a.m[1]=2*(x*y-w*z);a.m[2]=2*(x*z+w*y);
    a.m[4]=2*(x*y+w*z);a.m[5]=1-2*(x*x+z*z);a.m[6]=2*(y*z-w*x);
    a.m[8]=2*(x*z-w*y);a.m[9]=2*(y*z+w*x);a.m[10]=1-2*(x*x+y*y);
    a.m[3]=a.m[7]=a.m[11]=0;
    const auto t=to-turn(a,from);
    a.m[3]=t.x;a.m[7]=t.y;a.m[11]=t.z;
    return a;
}
// The nearest rotation of a matrix with little shear, whatever its scale.
inline Quat rotation(const Affine &a) {
    const auto *m=a.m;
    Vec3 x{m[0],m[4],m[8]},y{m[1],m[5],m[9]};
    const float lx=std::sqrt(dot(x,x));
    if (!(lx>1e-6f)) return {0,0,0,1};
    x=x*(1/lx);
    y=y-x*dot(x,y);
    const float ly=std::sqrt(dot(y,y));
    if (!(ly>1e-6f)) return {0,0,0,1};
    y=y*(1/ly);
    const auto z=cross(x,y);
    const float t=x.x+y.y+z.z;
    Quat q;
    if (t>0) {
        const float s=std::sqrt(t+1)*2;
        q={(y.z-z.y)/s,(z.x-x.z)/s,(x.y-y.x)/s,s/4};
    } else if (x.x>y.y && x.x>z.z) {
        const float s=std::sqrt(1+x.x-y.y-z.z)*2;
        q={s/4,(y.x+x.y)/s,(z.x+x.z)/s,(y.z-z.y)/s};
    } else if (y.y>z.z) {
        const float s=std::sqrt(1+y.y-x.x-z.z)*2;
        q={(y.x+x.y)/s,s/4,(z.y+y.z)/s,(z.x-x.z)/s};
    } else {
        const float s=std::sqrt(1+z.z-x.x-y.y)*2;
        q={(z.x+x.z)/s,(z.y+y.z)/s,s/4,(x.y-y.x)/s};
    }
    return math::normalize(q);
}
// Lengths of the three axes after the matrix, 1 without scale.
inline Vec3 stretch(const Affine &a) {
    const auto *m=a.m;
    const auto n=[](float x,float y,float z) {return std::sqrt(x*x+y*y+z*z);};
    return {n(m[0],m[4],m[8]),n(m[1],m[5],m[9]),n(m[2],m[6],m[10])};
}
}
