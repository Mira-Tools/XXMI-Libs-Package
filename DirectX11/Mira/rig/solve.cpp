#include "rig.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <unordered_map>

namespace mira::rig {
namespace {
constexpr float degrees=180/math::pi;
// What a pair of limbs must reach to count. Made-up people reach 8 and more.
constexpr float leastLegs=5,leastArms=5;
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Vec3 unit(Vec3 v) {const float l=length(v);return l>1e-9f?v*(1/l):Vec3{0,0,1};}
Vec3 flat(Vec3 v) {return {v.x,v.y,0};}
float to_line(Vec3 p,Vec3 a,Vec3 b) {
    const auto d=unit(b-a),v=p-a;
    return length(v-d*dot(v,d));
}
[[noreturn]] void fail(const std::string &why) {throw std::runtime_error(why);}
}

struct Analysis {
    // Everything known about one bone, over the sections that show it.
    struct Cloud {double mass{};Vec3 mean{},low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};std::array<double,6> spread{};};
    struct Seam {float mass{};Vec3 mean{};};
    // Where two bones stay together, whatever the pose.
    struct Joint {Vec3 at{};float residual{},error{},turned{};}; // turned: radians between the two on average
    struct Limb {
        int end{},lower{},upper{};     // hand, forearm, upper arm
        Vec3 tip{},middle{},root{};    // wrist, elbow, shoulder
        float score=-1e9f;
    };

    const Observer &seen;
    int n{};
    size_t frames{};
    std::vector<Cloud> cloud;
    std::vector<Seam> seams;           // n x n
    std::vector<std::vector<int>> touching; // the bones each one shares more than a vertex with
    std::vector<Affine> pose;          // frames x n
    std::vector<char> usable;          // frames x n
    std::vector<uint64_t> later;       // n rows of bits: certainly after this bone in the skeleton
    size_t words{};
    std::vector<int> rank,order;
    std::vector<int> parent;
    std::vector<Joint> joint;          // with the parent
    std::vector<std::vector<int>> children;
    float ground{},height{};
    Vec3 side{1,0,0};
    float center{};
    std::vector<int> mirror;           // the bone itself on the midline, -1 without a counterpart

    explicit Analysis(const Observer &o):seen(o),n(int(o.groups)),frames(o.samples.size()) {
        if (!frames || n<15) fail("too few bones");
        if (n>2048) fail("too many bones");
        gather();
        arrange();
        connect();
        reflect();
    }

    const Seam &seam(int a,int b) const {return seams[size_t(a)*size_t(n)+size_t(b)];}
    bool after(int a,int b) const {return later[size_t(a)*words+size_t(b)/64]>>(b%64)&1;} // b after a
    float lateral(Vec3 p) const {return dot(p,side)-center;}
    float up(Vec3 p) const {return (p.z-ground)/height;}
    Vec3 reflected(Vec3 p) const {return p-side*(2*lateral(p));}

    void gather() {
        cloud.resize(size_t(n));
        seams.resize(size_t(n)*size_t(n));
        struct Sum {double x{},y{},z{},xx{},xy{},xz{},yy{},yz{},zz{};};
        std::vector<Sum> sums(static_cast<size_t>(n));
        const auto &shapes=seen.shapes;
        for (size_t s=0;s<shapes.size();++s) {
            const auto bone=[&](size_t slot) {return size_t(seen.group[seen.firstSlot[s]+slot]);};
            for (size_t i=0;i<shapes[s].slots.size();++i) {
                const auto &q=shapes[s].slots[i];
                auto &c=cloud[bone(i)];
                auto &t=sums[bone(i)];
                const double x=q.mean.x,y=q.mean.y,z=q.mean.z,m=q.mass;
                c.mass+=m;t.x+=m*x;t.y+=m*y;t.z+=m*z;
                t.xx+=m*(q.spread[0]+x*x);t.xy+=m*(q.spread[1]+x*y);t.xz+=m*(q.spread[2]+x*z);
                t.yy+=m*(q.spread[3]+y*y);t.yz+=m*(q.spread[4]+y*z);t.zz+=m*(q.spread[5]+z*z);
                c.low={std::min(c.low.x,q.low.x),std::min(c.low.y,q.low.y),std::min(c.low.z,q.low.z)};
                c.high={std::max(c.high.x,q.high.x),std::max(c.high.y,q.high.y),std::max(c.high.z,q.high.z)};
            }
            for (const auto &q:shapes[s].seams) {
                const auto a=bone(q.a),b=bone(q.b);
                if (a==b) continue;
                for (const auto at:{a*size_t(n)+b,b*size_t(n)+a}) {
                    auto &t=seams[at];
                    const float m=t.mass+float(q.mass);
                    t.mean=(t.mean*t.mass+q.mean*float(q.mass))*(1/m);
                    t.mass=m;
                }
            }
        }
        touching.resize(size_t(n));
        for (int a=0;a<n;++a) for (int b=0;b<n;++b) if (seam(a,b).mass>1) touching[size_t(a)].push_back(b);
        float low=1e9f,high=-1e9f;
        for (size_t i=0;i<cloud.size();++i) {
            auto &c=cloud[i];
            const auto &t=sums[i];
            const double m=c.mass,x=t.x/m,y=t.y/m,z=t.z/m;
            c.mean={float(x),float(y),float(z)};
            c.spread={t.xx/m-x*x,t.xy/m-x*y,t.xz/m-x*z,t.yy/m-y*y,t.yz/m-y*z,t.zz/m-z*z};
            low=std::min(low,c.low.z);
            high=std::max(high,c.high.z);
        }
        ground=low;
        height=high-low;
        if (!(height>40 && height<500)) fail("not the size of a person");
        pose.resize(frames*size_t(n));
        usable.resize(frames*size_t(n));
        std::vector<int> first(size_t(n),-1);
        for (size_t i=0;i<seen.slots;++i) if (first[seen.group[i]]<0) first[seen.group[i]]=int(i);
        for (size_t f=0;f<frames;++f) for (int b=0;b<n;++b) {
            const auto &m=seen.samples[f][size_t(first[size_t(b)])];
            pose[f*size_t(n)+size_t(b)]=m;
            const float d=determinant(m);
            usable[f*size_t(n)+size_t(b)]=d>.3f && d<3;
        }
    }

    // Every table lists its bones in the order of the skeleton. Together they fix most of it.
    void arrange() {
        words=(size_t(n)+63)/64;
        later.assign(size_t(n)*words,0);
        std::vector<std::vector<int>> next(static_cast<size_t>(n));
        std::vector<int> waiting(static_cast<size_t>(n));
        for (size_t s=0;s<seen.shapes.size();++s) {
            int last=-1;
            std::vector<char> met(static_cast<size_t>(n));
            for (size_t i=0;i<seen.shapes[s].slots.size();++i) {
                const int b=int(seen.group[seen.firstSlot[s]+i]);
                if (met[size_t(b)]) continue;
                met[size_t(b)]=1;
                if (last>=0) {next[size_t(last)].push_back(b);++waiting[size_t(b)];}
                last=b;
            }
        }
        std::vector<char> placed(static_cast<size_t>(n));
        for (int k=0;k<n;++k) {
            // The one that goes on where the last one stopped keeps limbs in one piece.
            int pick=-1;
            for (int b=0;b<n;++b) if (!placed[size_t(b)] && (pick<0 || waiting[size_t(b)]<waiting[size_t(pick)])) pick=b;
            if (!order.empty())
                for (const int b:next[size_t(order.back())]) if (!placed[size_t(b)] && waiting[size_t(b)]<=0) {pick=b;break;}
            placed[size_t(pick)]=1;
            order.push_back(pick);
            for (const int b:next[size_t(pick)]) --waiting[size_t(b)];
        }
        rank.resize(size_t(n));
        for (int i=0;i<n;++i) rank[size_t(order[size_t(i)])]=i;
        for (int i=n;i--;) {
            const auto a=size_t(order[size_t(i)]);
            for (const int b:next[a]) if (rank[size_t(b)]>i) {
                later[a*words+size_t(b)/64]|=uint64_t(1)<<(b%64);
                for (size_t w=0;w<words;++w) later[a*words+w]|=later[size_t(b)*words+w];
            }
        }
    }

    // How far two bones carry a point apart, on average.
    float apart(int p,int c,Vec3 x) const {
        double sum{};
        size_t used{};
        for (size_t f=0;f<frames;++f) {
            const size_t row=f*size_t(n);
            if (!usable[row+size_t(p)] || !usable[row+size_t(c)]) continue;
            sum+=length(transform(pose[row+size_t(p)],x)-transform(pose[row+size_t(c)],x));
            ++used;
        }
        return used?float(sum/double(used)):1e9f;
    }
    // A twist bone can take the skin at the end of a limb, so that the limb and the next one share no vertex. Then
    // the seam that moves least against both marks the joint.
    std::optional<Vec3> between(int p,int c) const {
        std::optional<Vec3> best;
        float least=.03f*height;
        const auto &near=touching[size_t(p)];
        for (const int t:touching[size_t(c)]) {
            if (t==p) continue;
            const auto &b=seam(t,c);
            if (const auto &a=seam(p,t);a.mass>1) {
                for (const auto &x:{a.mean,b.mean}) if (const float d=apart(p,c,x);d<least) {least=d;best=x;}
            } else if (std::any_of(near.begin(),near.end(),[&](int u) {return u!=c && seam(u,t).mass>1;}))
                // Two twist bones in a row.
                if (const float d=apart(p,c,b.mean);d<least) {least=d;best=b.mean;}
        }
        return best;
    }

    // The point both bones move alike: (Rp-Rc) x = tc-tp in every frame. A hinge leaves its axis open, and a pair
    // that never turned leaves everything open, so the vertices the two share fill in what the frames do not say.
    Joint meet(int p,int c,const Joint *hint=nullptr) const {
        const auto &shared=seam(p,c);
        Vec3 guess;
        float trust;
        if (shared.mass>0) {guess=shared.mean;trust=3;}
        else if (const auto skin=between(p,c)) {guess=*skin;trust=3;}
        else if (hint && hint->error<8) {guess=hint->at;trust=std::max(hint->error,.5f);}
        else {
            const auto &a=cloud[size_t(p)],&b=cloud[size_t(c)];
            const auto middle=[](float al,float ah,float bl,float bh) {
                return al>bh?(al+bh)*.5f:bl>ah?(bl+ah)*.5f:(std::max(al,bl)+std::min(ah,bh))*.5f;
            };
            guess={middle(a.low.x,a.high.x,b.low.x,b.high.x),middle(a.low.y,a.high.y,b.low.y,b.high.y),
                   middle(a.low.z,a.high.z,b.low.z,b.high.z)};
            trust=12;
        }
        double A[6]{},g[3]{},c0{};
        size_t used{};
        for (size_t f=0;f<frames;++f) {
            const size_t row=f*size_t(n);
            if (!usable[row+size_t(p)] || !usable[row+size_t(c)]) continue;
            const auto &P=pose[row+size_t(p)],&C=pose[row+size_t(c)];
            const auto d=transform(C,guess)-transform(P,guess);
            const double r[3]={d.x,d.y,d.z};
            for (int i=0;i<3;++i) {
                const double x=P.m[4*i]-C.m[4*i],y=P.m[4*i+1]-C.m[4*i+1],z=P.m[4*i+2]-C.m[4*i+2];
                A[0]+=x*x;A[1]+=x*y;A[2]+=x*z;A[3]+=y*y;A[4]+=y*z;A[5]+=z*z;
                g[0]+=x*r[i];g[1]+=y*r[i];g[2]+=z*r[i];
                c0+=r[i]*r[i];
            }
            ++used;
        }
        if (!used) return {guess,1e3f,trust};
        const double k=1./double(used);
        for (auto &v:A) v*=k;
        for (auto &v:g) v*=k;
        c0*=k;
        // Frames of one take are alike, so more of them add little.
        constexpr double noise=.02;
        const double weight=std::min<double>(double(used),8)/(noise*noise),prior=1./(double(trust)*trust);
        const double a=A[0]*weight+prior,b=A[1]*weight,cc=A[2]*weight,e=A[3]*weight+prior,h=A[4]*weight,i=A[5]*weight+prior;
        const double c00=e*i-h*h,c01=cc*h-b*i,c02=b*h-cc*e,c11=a*i-cc*cc,c12=b*cc-a*h,c22=a*e-b*b;
        const double det=a*c00+b*c01+cc*c02,q=weight/det;
        const double x=(c00*g[0]+c01*g[1]+c02*g[2])*q,y=(c01*g[0]+c11*g[1]+c12*g[2])*q,z=(c02*g[0]+c12*g[1]+c22*g[2])*q;
        const double left=c0-2*(x*g[0]+y*g[1]+z*g[2])+x*(A[0]*x+A[1]*y+A[2]*z)+y*(A[1]*x+A[3]*y+A[4]*z)+z*(A[2]*x+A[4]*y+A[5]*z);
        return {guess+Vec3{float(x),float(y),float(z)},float(std::sqrt(std::max(left,0.))),float(std::sqrt((c00+c11+c22)/det)),float(std::sqrt((A[0]+A[3]+A[5])*.5))};
    }
    static float outside(const Cloud &c,Vec3 p) {
        const auto over=[](float v,float low,float high) {return std::max({low-v,v-high,0.f});};
        return length({over(p.x,c.low.x,c.high.x),over(p.y,c.low.y,c.high.y),over(p.z,c.low.z,c.high.z)});
    }

    void adopt(int c,const std::vector<char> &banned,std::vector<float> &price) {
        const auto &own=cloud[size_t(c)];
        const int k=rank[size_t(c)];
        float most=0;
        for (int p=0;p<n;++p) if (p!=c && !after(c,p)) most=std::max(most,seam(p,c).mass);
        float best=16;
        int pick=-1;
        Joint met{own.mean,0,12};
        for (int p=0;p<n;++p) {
            if (p==c || after(c,p) || banned[size_t(p)]) continue;
            const auto &other=cloud[size_t(p)];
            const float mass=seam(p,c).mass;
            // A twist bone that comes later in the skeleton can lie between a limb and its child.
            const bool bridged=mass<=0 && between(p,c);
            if (mass<=0 && !bridged && outside(own,{std::clamp(own.mean.x,other.low.x,other.high.x),std::clamp(own.mean.y,other.low.y,other.high.y),
                                        std::clamp(own.mean.z,other.low.z,other.high.z)})>.1f*height) continue;
            const auto j=meet(p,c);
            // A parent carries the joint exactly, but for what the compression of an animation leaves.
            const float slip=j.residual/.03f;
            float cost=1.5f*std::log2(1+slip*slip)+2.5f*(1-(most>0?std::sqrt(mass/most):0))+
                (outside(own,j.at)+(bridged?.02f*height:outside(other,j.at)))/(.02f*height)+std::min(j.turned/.35f,1.f);
            // Armour that shares no vertex with anything carries nothing that has skin.
            if (touching[size_t(p)].empty() && !touching[size_t(c)].empty()) cost+=4;
            // Two bones no table lists together may stand in either order.
            if (!after(p,c)) cost+=rank[size_t(p)]<k?.5f:3;
            if (cost<best) {best=cost;pick=p;met=j;}
        }
        price[size_t(c)]=best;
        parent[size_t(c)]=pick;
        joint[size_t(c)]=met;
    }
    void connect() {
        parent.assign(size_t(n),-1);
        joint.resize(size_t(n));
        std::vector<float> price(static_cast<size_t>(n));
        std::vector<char> banned(static_cast<size_t>(n));
        for (const int c:order) adopt(c,banned,price);
        // Uncertain orders can close a loop. The weakest link of it finds another parent, outside of the loop.
        for (int b=0;b<n;++b) {
            for (;;) {
                int at=b,weak=b,steps=0;
                for (;at>=0 && steps<=n;++steps) {at=parent[size_t(at)];if (at==b) break;if (at>=0 && price[size_t(at)]>price[size_t(weak)]) weak=at;}
                if (at!=b) break;
                std::fill(banned.begin(),banned.end(),char(0));
                for (int o=0;o<n;++o) {
                    int up=o,far=0;
                    for (;up>=0 && up!=weak && far<=n;++far) up=parent[size_t(up)];
                    banned[size_t(o)]=up==weak;
                }
                adopt(weak,banned,price);
            }
        }
        children.assign(size_t(n),{});
        for (int b=0;b<n;++b) if (parent[size_t(b)]>=0) children[size_t(parent[size_t(b)])].push_back(b);
        for (auto &list:children) std::sort(list.begin(),list.end(),[&](int a,int b) {return rank[size_t(a)]<rank[size_t(b)];});
    }

    // How far the two halves of the body match for a plane, and who matches whom.
    float match(Vec3 normal,float offset,std::vector<int> *pairs) const {
        double score{},total{};
        std::vector<int> best(size_t(n),-1);
        std::vector<float> far(size_t(n),1e9f);
        for (int b=0;b<n;++b) {
            const auto &c=cloud[size_t(b)];
            const auto image=c.mean-normal*(2*(dot(c.mean,normal)-offset));
            for (int o=0;o<n;++o) {
                const auto &d=cloud[size_t(o)];
                const float gap=length(d.mean-image)+.03f*height*std::abs(float(std::log(d.mass/c.mass)));
                if (gap<far[size_t(b)]) {far[size_t(b)]=gap;best[size_t(b)]=o;}
            }
            // What lies in the plane matches itself and says nothing.
            const float off=std::abs(dot(c.mean,normal)-offset);
            const double w=std::sqrt(c.mass)*std::min(1.f,off/(.03f*height));
            const float slack=.01f*height;
            total+=std::sqrt(c.mass);
            score+=w*std::exp(-far[size_t(b)]*far[size_t(b)]/(2*slack*slack));
        }
        if (pairs) {
            pairs->assign(size_t(n),-1);
            for (int b=0;b<n;++b) {
                const int o=best[size_t(b)];
                if (o>=0 && best[size_t(o)]==b && far[size_t(b)]<.05f*height) (*pairs)[size_t(b)]=o;
                else if (std::abs(dot(cloud[size_t(b)].mean,normal)-offset)<.012f*height) (*pairs)[size_t(b)]=b;
            }
        }
        return float(score/total);
    }
    float symmetry{};
    void reflect() {
        double mass{};
        Vec3 mean{};
        for (const auto &c:cloud) {const double m=std::sqrt(c.mass);mass+=m;mean=mean+c.mean*float(m);}
        mean=mean*float(1/mass);
        for (int step=0;step<36;++step) {
            const float angle=float(step)*5/degrees;
            const Vec3 normal{std::cos(angle),std::sin(angle),0};
            for (const float offset:{0.f,dot(mean,normal)}) if (const float s=match(normal,offset,nullptr);s>symmetry+1e-3f) {
                symmetry=s;
                side=normal;
                center=offset;
            }
        }
        if (symmetry<.35f) fail("the reference pose has no two like halves");
        match(side,center,&mirror);
    }

    // 1 for a limb around its bone, near 0 for a panel of cloth.
    float roundness(int b,Vec3 along) const {
        const auto u=unit(along),x=unit(cross(u,std::abs(u.z)<.9f?Vec3{0,0,1}:Vec3{1,0,0})),y=cross(u,x);
        const auto &s=cloud[size_t(b)].spread;
        const auto form=[&](Vec3 a,Vec3 c) {
            return a.x*(s[0]*c.x+s[1]*c.y+s[2]*c.z)+a.y*(s[1]*c.x+s[3]*c.y+s[4]*c.z)+a.z*(s[2]*c.x+s[4]*c.y+s[5]*c.z);
        };
        const double p=form(x,x),q=form(x,y),r=form(y,y),half=(p+r)/2,root=std::sqrt((p-r)*(p-r)/4+q*q);
        return half+root>1e-9?float(std::sqrt(std::max(half-root,0.)/(half+root))):0;
    }
    // The most a direction fixed to one bone swings as the other bone sees it, against the reference pose.
    float swing(int p,int c,Vec3 along) const {
        const auto u=unit(along);
        float least=1;
        for (size_t f=0;f<frames;++f) {
            const size_t row=f*size_t(n);
            if (!usable[row+size_t(p)] || !usable[row+size_t(c)]) continue;
            least=std::min(least,dot(unit(turn(pose[row+size_t(p)],u)),unit(turn(pose[row+size_t(c)],u))));
        }
        return std::acos(std::clamp(least,-1.f,1.f))*degrees;
    }
    // How much two bones turn against each other from frame to frame.
    float play(int p,int c) const {
        std::optional<Quat> first;
        float least=1;
        for (size_t f=0;f<frames;++f) {
            const size_t row=f*size_t(n);
            if (!usable[row+size_t(p)] || !usable[row+size_t(c)]) continue;
            const auto a=rotation(pose[row+size_t(p)]),b=rotation(pose[row+size_t(c)]);
            const auto q=Quat{-a.x,-a.y,-a.z,a.w}*b;
            if (!first) first=q;
            least=std::min(least,std::abs(dot(*first,q)));
        }
        return 2*std::acos(std::clamp(least,0.f,1.f))*degrees;
    }
    // A bone's turn as another bone sees it, one per usable frame.
    template<class F> void turns(int p,int c,int d,F use) const {
        for (size_t f=0;f<frames;++f) {
            const size_t row=f*size_t(n);
            if (!usable[row+size_t(p)] || !usable[row+size_t(c)] || !usable[row+size_t(d)]) continue;
            const auto back=[](Quat q) {return Quat{-q.x,-q.y,-q.z,q.w};};
            const auto a=back(rotation(pose[row+size_t(p)]));
            use(math::normalize(a*rotation(pose[row+size_t(c)])),math::normalize(a*rotation(pose[row+size_t(d)])));
        }
    }
    static float twist(Quat q,Vec3 axis) {
        if (q.w<0) q={-q.x,-q.y,-q.z,-q.w};
        return 2*std::atan2(dot({q.x,q.y,q.z},axis),q.w)*degrees;
    }
    // The share of one bone's twist another one takes. `up` sees the driver, `limb` sees the follower.
    struct Fit {float share{},error=1e9f,seen{};};
    Fit follow_twist(int up,int driver,int limb,int b,Vec3 axis) const {
        std::vector<float> x,y;
        turns(up,driver,driver,[&](Quat q,Quat) {x.push_back(twist(q,axis));});
        turns(limb,b,b,[&](Quat q,Quat) {y.push_back(twist(q,axis));});
        Fit f;
        if (x.empty() || x.size()!=y.size()) return f;
        double xy{},xx{};
        for (size_t i=0;i<x.size();++i) {xy+=double(x[i])*y[i];xx+=double(x[i])*x[i];f.seen=std::max(f.seen,std::abs(x[i]));}
        if (xx<1e-6) return f;
        f.share=float(xy/xx);
        double sum{};
        for (size_t i=0;i<x.size();++i) sum+=(y[i]-f.share*x[i])*(y[i]-f.share*x[i]);
        f.error=float(std::sqrt(sum/double(x.size())));
        return f;
    }
    // How far between two bones a third one stands, when it always does.
    Fit follow_blend(int a,int c,int b) const {
        std::vector<std::pair<Quat,Quat>> list;
        Fit best;
        turns(a,c,b,[&](Quat whole,Quat part) {list.push_back({whole,part});best.seen=std::max(best.seen,2*std::acos(std::clamp(std::abs(whole.w),0.f,1.f))*degrees);});
        for (int step=2;step<=18 && !list.empty();++step) {
            const float s=float(step)*.05f;
            double sum{};
            for (const auto &[whole,part]:list) {
                const float off=2*std::acos(std::clamp(std::abs(dot(math::slerp({0,0,0,1},whole,s),part)),0.f,1.f))*degrees;
                sum+=off*off;
            }
            if (const float error=float(std::sqrt(sum/double(list.size())));error<best.error) {best.error=error;best.share=s;}
        }
        return best;
    }
    std::vector<int> path(int b,size_t most=16) const {
        std::vector<int> up{b};
        for (int p=parent[size_t(b)];p>=0 && up.size()<most;p=parent[size_t(p)]) up.push_back(p);
        return up;
    }
    // The cloud of a bone together with everything that hangs from it nearby.
    Cloud whole(int b,float reach) const {
        Cloud sum=cloud[size_t(b)];
        std::vector<int> open=children[size_t(b)];
        const auto from=joint[size_t(b)].at;
        while (!open.empty()) {
            const int c=open.back();
            open.pop_back();
            if (length(joint[size_t(c)].at-from)>reach) continue;
            const auto &t=cloud[size_t(c)];
            sum.mean=(sum.mean*float(sum.mass)+t.mean*float(t.mass))*float(1/(sum.mass+t.mass));
            sum.mass+=t.mass;
            sum.low={std::min(sum.low.x,t.low.x),std::min(sum.low.y,t.low.y),std::min(sum.low.z,t.low.z)};
            sum.high={std::max(sum.high.x,t.high.x),std::max(sum.high.y,t.high.y),std::max(sum.high.z,t.high.z)};
            open.insert(open.end(),children[size_t(c)].begin(),children[size_t(c)].end());
        }
        return sum;
    }

    // The best two segments above an end bone, among the joints on the way up.
    template<class Allowed> Limb limb(int end,Allowed allowed) const {
        Limb best;
        const auto way=path(end);
        for (size_t i=1;i+1<way.size();++i) for (size_t j=i+1;j<way.size();++j) {
            if (parent[size_t(way[j])]<0) break;
            Limb l{end,way[i],way[j],joint[size_t(end)].at,joint[size_t(way[i])].at,joint[size_t(way[j])].at};
            const float a=length(l.tip-l.middle),b=length(l.middle-l.root);
            if (a<.06f*height || b<.06f*height || !allowed(l,a,b)) continue;
            float score=-4*std::abs(std::log(a/b));
            score-=10*std::max(0.f,to_line(l.middle,l.root,l.tip)/(a+b)-.1f);
            score+=2*std::min(swing(way[i+1],way[i],l.tip-l.middle),25.f)/25;
            score+=1.5f*(roundness(l.lower,l.tip-l.middle)+roundness(l.upper,l.middle-l.root));
            l.score=score;
            // A helper at the joint bends half as much at the same place. The limb is the one nearer to the end.
            const bool same=best.score>-1e8f && length(l.middle-best.middle)+length(l.root-best.root)<.02f*height;
            if (score>best.score+(same?1.f:0.f)) best=l;
        }
        return best;
    }
    // Both sides at once: a limb only counts together with its counterpart. Returns how good the best pair is.
    template<class Allowed,class Extra> float limbs(Allowed allowed,Extra extra,Limb (&out)[2]) const {
        float best=-1e9f;
        for (int b=0;b<n;++b) {
            const int o=mirror[size_t(b)];
            if (o<0 || o==b || lateral(cloud[size_t(b)].mean)<0) continue;
            const auto near=limb(b,allowed);
            if (near.score<-1e8f) continue;
            const auto far=limb(o,allowed);
            if (far.score<-1e8f) continue;
            const float gap=length(reflected(near.middle)-far.middle)+length(reflected(near.root)-far.root);
            const float score=near.score+far.score+extra(near)+extra(far)-gap/(.02f*height);
            if (score>best) {best=score;out[0]=near;out[1]=far;}
        }
        return best;
    }

    struct Digit {std::vector<int> bones;Vec3 base{},tip{};};
    // Chains of short bones on a hand.
    std::vector<Digit> digits(int hand,Vec3 wrist,Vec3 along) const {
        std::vector<Digit> found;
        const auto ahead=unit(along);
        for (const int root:children[size_t(hand)]) {
            Digit d;
            for (int b=root;b>=0;) {
                d.bones.push_back(b);
                int next=-1;
                for (const int c:children[size_t(b)]) if (next<0 || cloud[size_t(c)].mass>cloud[size_t(next)].mass) next=c;
                b=next;
            }
            if (d.bones.size()<2 || d.bones.size()>5) continue;
            d.base=joint[size_t(d.bones[0])].at;
            d.tip=cloud[size_t(d.bones.back())].mean;
            const float reach=length(d.tip-d.base);
            if (length(d.base-wrist)>.085f*height || reach<.01f*height || reach>.075f*height) continue;
            // Fingers continue the arm. A cuff or a sleeve goes back or hangs down.
            if (dot(d.tip-wrist,ahead)<.35f*length(d.tip-wrist)) continue;
            found.push_back(std::move(d));
        }
        return found;
    }

    // What the solver saw, one bone a line, to find out from a report why a character was refused.
    std::string describe() const {
        std::string out;
        char line[256];
        const auto add=[&](const char *format,auto... values) {snprintf(line,sizeof line,format,values...);out+=line;};
        add("height %.1f ground %.1f side %.2f %.2f center %.2f symmetry %.2f frames %zu\nbone order mirror parent mass mean joint residual error\n",
            height,ground,side.x,side.y,center,symmetry,frames);
        for (const int b:order) {
            const auto &c=cloud[size_t(b)];
            const auto &j=joint[size_t(b)];
            add("%d %d %d %d %.0f  %.1f %.1f %.1f  %.1f %.1f %.1f  %.3f %.2f\n",b,rank[size_t(b)],mirror[size_t(b)],parent[size_t(b)],c.mass,
                c.mean.x,c.mean.y,c.mean.z,j.at.x,j.at.y,j.at.z,j.residual,j.error);
        }
        return out;
    }
    static std::string describe(const char *what,const Limb &l) {
        char line[256];
        snprintf(line,sizeof line,"%s %d %d %d  %.1f %.1f %.1f  %.1f %.1f %.1f  %.1f %.1f %.1f  score %.2f\n",what,l.end,l.lower,l.upper,
            l.tip.x,l.tip.y,l.tip.z,l.middle.x,l.middle.y,l.middle.z,l.root.x,l.root.y,l.root.z,l.score);
        return line;
    }
    Rig build(std::string *report);
};

Rig Analysis::build(std::string *report) {
    Rig rig;
    rig.height=height;
    // Legs: down from the hip, near the ground, and a foot that points somewhere.
    Limb leg[2],arm[2];
    const auto foot_ahead=[&](const Limb &l) {return length(flat(whole(l.end,.12f*height).mean-l.tip));};
    const float legsFound=limbs([&](const Limb &l,float a,float b) {
            const float hip=up(l.root),ankle=up(l.tip),width=std::abs(lateral(l.root));
            return hip>.3f && hip<.68f && ankle>.005f && ankle<.16f && l.root.z>l.middle.z && l.middle.z>l.tip.z &&
                width>.012f*height && width<.11f*height && a<.36f*height && b<.36f*height && lateral(l.root)*lateral(l.tip)>0;
        },[&](const Limb &l) {
            const auto shoe=whole(l.end,.12f*height);
            return 2*std::min(1.f,foot_ahead(l)/(.02f*height))+(up(shoe.low)<.05f?1.f:0.f)-
                8*std::abs(std::abs(lateral(l.root))-std::abs(lateral(l.tip)))/(.1f*height)*.5f;
        },leg);
    if (report && legsFound>-1e8f) *report+=describe("leg",leg[0])+describe("leg",leg[1]);
    if (legsFound<leastLegs) fail("no pair of legs");
    const auto hips=(leg[0].root+leg[1].root)*.5f;
    const float armsFound=limbs([&](const Limb &l,float a,float b) {
            if (l.end==leg[0].end || l.end==leg[1].end || l.end==leg[0].lower || l.end==leg[1].lower) return false;
            const float width=std::abs(lateral(l.root));
            return l.root.z>hips.z+.08f*height && up(l.root)<.97f && width>.02f*height && width<.2f*height && a<.27f*height && b<.27f*height &&
                std::abs(lateral(l.tip))>width-.01f*height && lateral(l.root)*lateral(l.tip)>0;
        },[&](const Limb &l) {
            return .9f*std::min<float>(5,float(digits(l.end,l.tip,l.tip-l.middle).size()));
        },arm);
    if (report && armsFound>-1e8f) *report+=describe("arm",arm[0])+describe("arm",arm[1]);
    if (armsFound<leastArms) fail("no pair of arms");
    // Without fingers only the end of the arm tells a hand. What goes on much longer is still the arm.
    for (const auto &a:arm) if (digits(a.end,a.tip,a.tip-a.middle).empty()) {
        std::vector<int> open{a.end};
        while (!open.empty()) {
            const int b=open.back();
            open.pop_back();
            if (length(cloud[size_t(b)].mean-a.tip)>.075f*height) throw Unclear("the hands are not clear yet, more movement is needed");
            for (const int c:children[size_t(b)]) if (length(joint[size_t(c)].at-a.tip)<.1f*height) open.push_back(c);
        }
    }
    if (arm[0].upper==leg[0].upper || arm[0].upper==leg[1].upper) fail("arms and legs share a bone");
    const auto shoulders=(arm[0].root+arm[1].root)*.5f;

    // The midline between them.
    const auto central=[&](int b) {return b>=0 && (mirror[size_t(b)]==b || std::abs(lateral(cloud[size_t(b)].mean))<.012f*height);};
    // A bone that hangs from something at the side is no part of the trunk. The first bone may have got any parent.
    const auto middle=[&](int b) {return central(b) && (std::abs(lateral(joint[size_t(b)].at))<.03f*height || !central(parent[size_t(b)]));};
    std::vector<char> limbBone(static_cast<size_t>(n));
    for (const auto &l:{leg[0],leg[1],arm[0],arm[1]}) limbBone[size_t(l.end)]=limbBone[size_t(l.lower)]=limbBone[size_t(l.upper)]=1;
    int pelvis=-1;
    float held=0;
    for (int b=0;b<n;++b) if (!limbBone[size_t(b)] && middle(b) && cloud[size_t(b)].mean.z<shoulders.z-.1f*height) {
        const float both=std::min(seam(b,leg[0].upper).mass,seam(b,leg[1].upper).mass);
        // The skeleton starts at the hips: of two bones that hold the thighs it is the earlier one.
        if (both>held*(pelvis>=0 && after(pelvis,b)?1.5f:1)) {held=both;pelvis=b;}
    }
    const auto way0=path(leg[0].upper),way1=path(leg[1].upper);
    if (pelvis<0) for (const int b:way0) if (b!=leg[0].upper && std::find(way1.begin(),way1.end(),b)!=way1.end() && middle(b)) {pelvis=b;break;}
    if (pelvis<0) {
        // Clothes can hide the hips so well that no vertex shows them. The lowest bone above does.
        for (int b=0;b<n;++b) if (!limbBone[size_t(b)] && middle(b) && cloud[size_t(b)].mean.z>hips.z-.03f*height && cloud[size_t(b)].mean.z<shoulders.z &&
            (pelvis<0 || rank[size_t(b)]<rank[size_t(pelvis)])) pelvis=b;
    }
    if (pelvis<0) fail("no bone between the legs");
    // The head carries the most of what is above the shoulders on the midline.
    int head=-1;
    double weight=0;
    for (int b=0;b<n;++b) if (b!=pelvis && middle(b) && cloud[size_t(b)].mean.z>shoulders.z+.02f*height) {
        double own=cloud[size_t(b)].mass;
        for (const int c:children[size_t(b)]) if (!middle(c)) own+=.3*cloud[size_t(c)].mass;
        // Hair ornaments sit on top. The head turns about a point near the neck.
        if (joint[size_t(b)].at.z>shoulders.z+.22f*height) own*=.2;
        if (own>weight) {weight=own;head=b;}
    }
    if (head<0) fail("no head above the shoulders");
    // What the head and the arms hang from, down to the hips.
    std::vector<int> trunk;
    const auto collect=[&](int from) {
        for (const int b:path(from,32)) {
            if (b==pelvis) break;
            if (b!=from && b!=head && middle(b) && !limbBone[size_t(b)] && std::find(trunk.begin(),trunk.end(),b)==trunk.end()) trunk.push_back(b);
        }
    };
    collect(head);
    collect(arm[0].upper);
    collect(arm[1].upper);
    std::erase_if(trunk,[&](int b) {
        const float z=joint[size_t(b)].at.z;
        return z<hips.z-.03f*height || z>joint[size_t(head)].at.z || cloud[size_t(b)].mean.z<hips.z;
    });
    // Upwards, and never against the order of the skeleton.
    for (size_t i=0;i<trunk.size();++i) {
        size_t next=trunk.size();
        for (size_t k=i;k<trunk.size();++k) {
            const bool waits=std::any_of(trunk.begin()+ptrdiff_t(i),trunk.end(),[&](int o) {return o!=trunk[k] && after(o,trunk[k]);});
            if (!waits && (next==trunk.size() || cloud[size_t(trunk[k])].mean.z<cloud[size_t(trunk[next])].mean.z)) next=k;
        }
        if (next<trunk.size()) std::swap(trunk[i],trunk[next]);
    }
    int neck=-1;
    if (!trunk.empty())
        // The neck starts above the arms and ends where the head begins.
        if (const int last=trunk.back();cloud[size_t(last)].mean.z>shoulders.z && joint[size_t(last)].at.z>shoulders.z-.03f*height && trunk.size()>1) {neck=last;trunk.pop_back();}
    if (trunk.empty()) fail("no spine between the hips and the shoulders");

    std::vector<int> roles(size_t(n),role::none);
    std::vector<int> above(size_t(n),-1); // the next body bone up
    std::vector<Joint> at=joint;
    const auto give=[&](int b,int r,int up) {
        roles[size_t(b)]=r;
        above[size_t(b)]=up;
        if (up>=0) {
            // The tree may have led through a twist bone, which holds the skin there. The joint is with the limb itself.
            const auto &was=joint[size_t(b)];
            const auto direct=meet(up,b,&was);
            if (parent[size_t(b)]!=up && direct.residual>.05f && was.residual<direct.residual*.5f) at[size_t(b)]=was;
            else at[size_t(b)]=direct;
        }
    };
    give(pelvis,role::pelvis,-1);
    at[size_t(pelvis)]={hips,0,.5f};
    {
        int below=pelvis;
        const size_t count=trunk.size();
        for (size_t i=0;i<count;++i) {
            const int r=i==0?role::spine:count==2?role::spine1:i==count-1?role::spine2:i==(count-1)/2+(count>3?1:0)?role::spine1:role::torso;
            give(trunk[i],r,below);
            below=trunk[i];
        }
        if (neck>=0) {give(neck,role::neck,below);below=neck;}
        give(head,role::head,below);
    }
    // Which way the feet point.
    const Vec3 forward{side.y,-side.x,0};
    float ahead{};
    for (const auto &l:leg) ahead+=dot(whole(l.end,.12f*height).mean-l.tip,forward)*.5f;
    if (std::abs(ahead)<.006f*height) fail("the feet do not show which way the body faces");
    // `side` becomes the right hand side: the cross product of up and ahead.
    if (ahead<0) {side=side*-1;center=-center;}
    rig.right[0]=side.x;
    rig.right[1]=side.y;

    const int chest=trunk.back();
    std::vector<std::vector<Digit>> fingers(2);
    for (int i=0;i<2;++i) {
        auto &a=arm[i],&l=leg[i];
        const bool leftArm=lateral(a.root)<0,leftLeg=lateral(l.root)<0;
        using namespace role;
        int from=chest;
        for (const int b:path(a.upper)) if (b!=a.upper) {
            if (roles[size_t(b)]!=none) {from=roles[size_t(b)]==role::neck || roles[size_t(b)]==role::head?chest:b;break;}
            if (std::abs(lateral(joint[size_t(b)].at))<std::abs(lateral(a.root)) && !limbBone[size_t(b)] && lateral(cloud[size_t(b)].mean)*lateral(a.root)>0) {
                give(b,of(clavicle,leftArm),chest);
                from=b;
                break;
            }
        }
        give(a.upper,of(upperarm,leftArm),from);
        give(a.lower,of(forearm,leftArm),a.upper);
        give(a.end,of(hand,leftArm),a.lower);
        give(l.upper,of(thigh,leftLeg),pelvis);
        give(l.lower,of(calf,leftLeg),l.upper);
        give(l.end,of(foot,leftLeg),l.lower);
        // Toes: the heaviest bone in front of the ankle.
        int tip=-1;
        for (const int c:children[size_t(l.end)]) {
            const auto away=cloud[size_t(c)].mean-l.tip;
            if (dot(away,rig.front())>.02f*height && up(joint[size_t(c)].at)<.1f && (tip<0 || cloud[size_t(c)].mass>cloud[size_t(tip)].mass)) tip=c;
        }
        if (tip>=0) give(tip,of(toe,leftLeg),l.end);
        fingers[size_t(i)]=digits(a.end,a.tip,a.tip-a.middle);
    }
    // Fingers. The thumb leaves the others at an angle and starts nearest to the wrist.
    for (int i=0;i<2;++i) {
        auto &list=fingers[size_t(i)];
        const auto &a=arm[i];
        const bool left=lateral(a.root)<0;
        if (list.size()<2) continue;
        std::sort(list.begin(),list.end(),[&](const Digit &x,const Digit &y) {
            double p{},q{};
            for (const int b:x.bones) p+=cloud[size_t(b)].mass;
            for (const int b:y.bones) q+=cloud[size_t(b)].mass;
            return p>q;
        });
        if (list.size()>5) {
            // Ornaments have no counterpart among four that lie side by side.
            std::stable_sort(list.begin(),list.end(),[](const Digit &x,const Digit &y) {return std::abs(int(x.bones.size())-3)<std::abs(int(y.bones.size())-3);});
            list.resize(5);
        }
        const auto direction=[](const Digit &d) {return unit(d.tip-d.base);};
        size_t thumb=0;
        float most=-1e9f;
        for (size_t t=0;t<list.size();++t) {
            Vec3 rest{};
            float reach{};
            for (size_t k=0;k<list.size();++k) if (k!=t) {rest=rest+direction(list[k]);reach+=length(list[k].base-a.tip);}
            reach/=float(list.size()-1);
            const float odd=(1-dot(direction(list[t]),unit(rest)))*4+(reach-length(list[t].base-a.tip))/(.01f*height);
            if (odd>most) {most=odd;thumb=t;}
        }
        std::swap(list[0],list[thumb]);
        Vec3 rest{};
        for (size_t k=1;k<list.size();++k) rest=rest+list[k].base*(1/float(list.size()-1));
        // Across the palm, from the side of the thumb.
        Vec3 along{};
        for (size_t k=1;k<list.size();++k) along=along+direction(list[k]);
        along=unit(along);
        Vec3 across{};
        for (size_t k=1;k<list.size();++k) {
            auto d=list[k].base-rest;
            d=d-along*dot(d,along);
            across=across+d*(dot(d,across)<0?-1.f:1.f);
        }
        if (dot(across,(list[0].base+list[0].tip)*.5f-rest)>0) across=across*-1;
        std::sort(list.begin()+1,list.end(),[&](const Digit &x,const Digit &y) {return dot(x.base,across)<dot(y.base,across);});
        for (size_t f=0;f<list.size();++f) {
            const auto &bones=list[f].bones;
            // A metacarpal in front of the three stays with the hand.
            const size_t skip=bones.size()>3?bones.size()-3:0;
            int up=a.end;
            for (size_t j=skip;j<bones.size() && j-skip<3;++j) {
                give(bones[j],role::of(role::Part(role::finger+int(f)*3),left,int(j-skip)),up);
                up=bones[j];
            }
        }
    }
    // Bones that spread the twist along a limb. How much each takes shows in the frames when the limb twists enough.
    struct Drive {int limb=-1,other=-1;float share{};bool blend{};};
    std::vector<Drive> drives(static_cast<size_t>(n));
    for (int i=0;i<2;++i) {
        const auto &a=arm[i],&l=leg[i];
        const bool left=lateral(a.root)<0;
        const struct {int limb,below,next;Vec3 from,to;int part;} segments[]={{a.upper,a.lower,-1,a.root,a.middle,role::armtwist},
            {a.lower,a.end,a.end,a.middle,a.tip,role::foretwist},{l.upper,l.lower,-1,l.root,l.middle,-1},{l.lower,l.end,l.end,l.middle,l.tip,-1}};
        for (const auto &g:segments) {
            std::vector<std::pair<float,int>> found;
            const float size=length(g.to-g.from);
            const auto axis=unit(g.to-g.from);
            for (int b=0;b<n;++b) {
                if (roles[size_t(b)]!=role::none) continue;
                // The tree may hang it from the bone at either end, which it touches as well.
                int holds=-1;
                for (const int p:path(b,6)) if (p!=b && roles[size_t(p)]!=role::none) {holds=p;break;}
                if (holds<0 || (holds!=g.limb && holds!=g.below && holds!=above[size_t(g.limb)])) continue;
                const auto &c=cloud[size_t(b)];
                const float where=dot(c.mean-g.from,axis)/size;
                if (where<.02f || where>1.05f || to_line(c.mean,g.from,g.to)>.12f*size) continue;
                // It turns about the limb and nothing else, and wraps around it.
                if (swing(g.limb,b,g.to-g.from)>4 || roundness(b,g.to-g.from)<.45f || c.mass<.05*cloud[size_t(g.limb)].mass) continue;
                if (holds!=g.limb && meet(g.limb,b).residual>std::max(.1f,2*joint[size_t(b)].residual)) continue;
                found.push_back({where,b});
            }
            std::sort(found.begin(),found.end());
            for (size_t k=0;k<found.size();++k) {
                const int b=found[k].second;
                if (g.part>=0 && k<3) give(b,role::of(role::Part(g.part),left,int(k)),g.limb);
                auto &d=drives[size_t(b)];
                d.limb=g.limb;
                d.other=g.next>=0?g.next:g.limb;
                const int up=g.next>=0?g.limb:above[size_t(g.limb)];
                const auto fit=follow_twist(up,d.other,g.limb,b,axis);
                if (fit.seen>6 && fit.error<3 && std::abs(fit.share)<1.2f) d.share=fit.share;
                else d.share=g.next>=0?std::clamp(found[k].first,.1f,.95f):0;
            }
        }
    }
    // Helpers that round off a bent joint: always the same way between the two bones that meet there.
    for (int b=0;b<n;++b) {
        if (roles[size_t(b)]!=role::none || drives[size_t(b)].limb>=0) continue;
        for (int c=0;c<n;++c) {
            const int a=above[size_t(c)],part=role::part(roles[size_t(c)]);
            if (a<0 || (part!=role::upperarm && part!=role::forearm && part!=role::thigh && part!=role::calf && part!=role::foot && part!=role::hand)) continue;
            if (length(cloud[size_t(b)].mean-at[size_t(c)].at)>.05f*height) continue;
            const auto fit=follow_blend(a,c,b);
            if (fit.seen>8 && fit.error<1.5f) {drives[size_t(b)]={a,c,fit.share,true};break;}
        }
    }

    // Both sides are alike in the reference pose. The better known joint helps the other one.
    for (int b=0;b<n;++b) {
        const int r=roles[size_t(b)];
        if (r<role::first || !role::left(r)) continue;
        for (int o=0;o<n;++o) if (roles[size_t(o)]==r+role::perSide) {
            auto &x=at[size_t(b)],&y=at[size_t(o)];
            const auto mx=reflected(x.at),my=reflected(y.at);
            if (length(mx-y.at)>2.5f+.5f*(x.error+y.error)) break;
            const float wx=1/(x.error*x.error+.01f),wy=1/(y.error*y.error+.01f);
            const auto fx=(x.at*wx+my*wy)*(1/(wx+wy)),fy=(y.at*wy+mx*wx)*(1/(wx+wy));
            x.at=fx;y.at=fy;
            x.error=y.error=std::sqrt(1/(wx+wy));
        }
    }
    for (const int b:trunk) at[size_t(b)].at=at[size_t(b)].at-side*lateral(at[size_t(b)].at);
    for (const int b:{neck,head}) if (b>=0) at[size_t(b)].at=at[size_t(b)].at-side*lateral(at[size_t(b)].at);

    // Cloth that barely moved can seem to hang from its neighbour. What shares the skin of the body and keeps an exact
    // joint with it hangs from the body.
    for (int b=0;b<n;++b) {
        const int p=parent[size_t(b)];
        if (p<0 || roles[size_t(b)]!=role::none || drives[size_t(b)].limb>=0 || roles[size_t(p)]!=role::none) continue;
        float most=.1f*seam(p,b).mass;
        for (const int a:touching[size_t(b)]) {
            if (roles[size_t(a)]==role::none || drives[size_t(a)].limb>=0 || seam(a,b).mass<=most) continue;
            const auto j=meet(a,b);
            if (j.residual>.06f) continue;
            most=seam(a,b).mass;
            parent[size_t(b)]=a;
            at[size_t(b)]=j;
        }
    }

    // Parents first: body bones from the hips outwards, then the rest in the order of the skeleton.
    std::vector<int> place(size_t(n),-1),sequence;
    const auto put=[&](auto &&self,int b) -> void {
        if (place[size_t(b)]>=0) return;
        if (above[size_t(b)]>=0) self(self,above[size_t(b)]);
        place[size_t(b)]=int(sequence.size());
        sequence.push_back(b);
    };
    for (const int b:order) if (roles[size_t(b)]!=role::none) put(put,b);
    const size_t body=sequence.size();
    for (const int b:order) if (roles[size_t(b)]==role::none) put(put,b);
    rig.bones.resize(size_t(n));
    float worst{};
    int unclear{};
    for (size_t i=0;i<sequence.size();++i) {
        const int b=sequence[i];
        auto &out=rig.bones[i];
        out.role=roles[size_t(b)];
        out.joint=at[size_t(b)].at;
        out.error=at[size_t(b)].error;
        if (const auto &d=drives[size_t(b)];d.limb>=0) {
            out.parent=out.anchor=place[size_t(d.limb)];
            out.second=place[size_t(d.other)];
            out.share=d.share;
            out.kind=d.blend?Kind::Blend:Kind::Twist;
            // A helper turns about the joint it covers.
            if (d.blend) out.joint=at[size_t(d.other)].at;
            continue;
        }
        if (i<body) {
            out.parent=above[size_t(b)]<0?-1:place[size_t(above[size_t(b)])];
            out.anchor=int(i);
            if (const int part=role::part(out.role);out.role==role::head || part==role::upperarm || part==role::forearm || part==role::hand ||
                part==role::thigh || part==role::calf || part==role::foot) if (out.error>worst) {worst=out.error;unclear=out.role;}
            continue;
        }
        // The first body bone on the way up, or the one it shares the most vertices with.
        int hold=-1;
        size_t steps{};
        for (const int p:path(b,64)) {
            if (p!=b && roles[size_t(p)]!=role::none) {hold=p;break;}
            ++steps;
        }
        if (hold<0) {
            float most=0,nearest=1e9f;
            for (int o=0;o<n;++o) if (roles[size_t(o)]!=role::none) {
                const float mass=seam(o,b).mass,gap=outside(cloud[size_t(o)],cloud[size_t(b)].mean);
                if (mass>most || (most<=0 && gap<nearest)) {hold=o;most=std::max(most,mass);nearest=std::min(nearest,gap);}
            }
        }
        // What sits on a twist bone goes with the limb: only bones of the body have a pose of their own.
        if (const int limb=drives[size_t(hold)].limb;limb>=0) hold=limb;
        const int up=parent[size_t(b)];
        out.anchor=place[size_t(hold)];
        out.parent=up>=0 && place[size_t(up)]<int(i)?place[size_t(up)]:out.anchor;
        const bool chained=!children[size_t(b)].empty() || steps>1;
        const bool front=dot(cloud[size_t(b)].mean-cloud[size_t(head)].mean,rig.front())>0;
        if (roles[size_t(hold)]==role::head && !chained && front && cloud[size_t(b)].mean.z<at[size_t(head)].at.z+.12f*height) out.kind=Kind::Face;
        else out.kind=chained || play(hold,b)>1.5f?Kind::Cloth:Kind::Rigid;
    }
    for (size_t s=0;s<seen.shapes.size();++s) {
        Section out;
        out.range=seen.shapes[s].range;
        for (size_t i=0;i<seen.shapes[s].slots.size();++i) {
            out.slots.push_back(seen.shapes[s].slots[i].slot);
            out.bones.push_back(int16_t(place[seen.group[seen.firstSlot[s]+i]]));
        }
        rig.sections.push_back(std::move(out));
    }

    // Lengths and places a person has, whatever the style.
    const auto where=[&](int r) {return rig.bones[size_t(rig.find(r))].joint;};
    using namespace role;
    float lengths[2][4];
    for (const bool l:{true,false}) {
        auto &v=lengths[l?0:1];
        for (const int r:{of(clavicle,l),of(upperarm,l),of(forearm,l),of(hand,l),of(thigh,l),of(calf,l),of(foot,l)})
            if (rig.find(r)<0 && r!=of(clavicle,l)) fail("no "+label(r));
        v[0]=length(where(of(upperarm,l))-where(of(forearm,l)));
        v[1]=length(where(of(forearm,l))-where(of(hand,l)));
        v[2]=length(where(of(thigh,l))-where(of(calf,l)));
        v[3]=length(where(of(calf,l))-where(of(foot,l)));
    }
    constexpr const char *names[]={"upper arms","forearms","thighs","calves"};
    float uneven{};
    for (int k=0;k<4;++k) {
        const float a=lengths[0][k],b=lengths[1][k],off=std::abs(a-b)/std::max(a,b);
        if (off>.15f) fail(std::string("uneven ")+names[k]);
        uneven=std::max(uneven,off);
    }
    const float legs=lengths[0][2]+lengths[0][3],arms=lengths[0][0]+lengths[0][1];
    if (arms<.35f*legs || arms>1.3f*legs) fail("arms and legs do not belong together");
    if (where(role::head).z<shoulders.z) fail("the head is below the shoulders");
    const float digitsFound=float(fingers[0].size()+fingers[1].size())/10;
    rig.confidence=std::clamp(.35f+.25f*std::min(1.f,digitsFound)+.25f*std::clamp((symmetry-.35f)/.4f,0.f,1.f)+.15f*std::clamp((leg[0].score+leg[1].score)/8,0.f,1.f)
        -.1f*std::max(0.f,worst-1)-uneven,0.f,1.f);
    if (worst>4) throw Unclear("the joint of the "+role::label(unclear)+" is not clear yet, more movement is needed");
    if (rig.confidence<.35f) fail("too little of it looks like a person");
    return rig;
}

bool alike(const Rig &a,const Rig &b) {
    int shared{};
    for (const auto &x:a.bones) {
        if (x.role==role::none || x.role==role::pelvis || role::part(x.role)>=role::armtwist) continue;
        const int o=b.find(x.role);
        if (o<0) continue;
        // Farther levels have fewer vertices to tell a joint by.
        if (length(x.joint-b.bones[size_t(o)].joint)>1.5f+x.error+b.bones[size_t(o)].error) return false;
        ++shared;
    }
    return shared>=12;
}

Rig Observer::solve(std::string *report) const {
    if (samples.empty()) fail("no frames yet");
    Analysis a(*this);
    if (report) *report=a.describe();
    return a.build(report);
}
}
