// Hair and skirts of made-up characters on their own springs: how deep a skirt reaches into the legs of a wild dance,
// that all frame rates show the same, that everything comes to rest, and what it costs.
// with: Mira/rig/observe.cpp Mira/rig/solve.cpp Mira/rig/dancer.cpp Mira/rig/swing.cpp Mira/motion/skeleton.cpp Mira/motion/retarget.cpp Mira/motion/contact.cpp Mira/motion/vmd.cpp
#include "synthetic_rig.h"
#include "synthetic_motion.h"
#include "../../DirectX11/Mira/rig/dancer.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace synthetic;
using namespace mira;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";failed=true;}} while(0)
static bool failed;

// Clothes that hang around the legs, and how far inside of them each vertex is.
struct Legs {
    const Character &c;
    std::vector<size_t> cloth;
    std::vector<float> rest;
    struct Tube {int from,to;float a,b;};
    std::vector<Tube> tubes;
    explicit Legs(const Character &c):c(c) {
        const float g=c.style.girth*c.style.height/165;
        for (const std::string p:{"L_","R_"}) {
            tubes.push_back({c.find(p+"Thigh"),c.find(p+"Calf"),7.6f*g,4.8f*g});
            tubes.push_back({c.find(p+"Calf"),c.find(p+"Foot"),4.8f*g,3.f*g});
        }
        for (size_t v=0;v<c.vertices.size();++v) {
            float share=0;
            for (const auto &[b,w]:c.vertices[v].weights) if (const auto &n=c.joints[size_t(b)].name;n.starts_with("Skirt") || n.starts_with("Coat")) share+=w;
            if (share>.95f) cloth.push_back(v);
        }
        std::vector<Affine> still(c.joints.size());
        std::vector<Vec3> at;
        for (const auto &v:c.vertices) at.push_back(v.at);
        rest.assign(cloth.size(),0);
        rest=depth(at,[&](int j) {return c.joints[size_t(j)].at;});
    }
    template<class F> std::vector<float> depth(const std::vector<Vec3> &at,F joint) const {
        std::vector<float> out(cloth.size());
        for (size_t i=0;i<cloth.size();++i) {
            float deep=-1e9f;
            for (const auto &t:tubes) {
                const auto a=joint(t.from),b=joint(t.to),p=at[cloth[i]];
                const float x=std::clamp(dot(p-a,b-a)/dot(b-a,b-a),0.f,1.f);
                deep=std::max(deep,t.a+(t.b-t.a)*x-math::distance(p,a+(b-a)*x));
            }
            out[i]=rest.empty()?0:std::max(0.f,deep-std::max(rest[i],0.f));
        }
        return out;
    }
};
static std::vector<const float *> pointers(const std::vector<std::vector<Affine>> &t) {std::vector<const float *> p;for (const auto &q:t) p.push_back(q[0].m);return p;}
static std::shared_ptr<const rig::Rig> solve(const Character &c) {
    std::vector<rig::Shape> shapes;
    for (const auto &r:c.ranges) shapes.push_back(rig::measure(c.mesh,r));
    rig::Observer o(shapes);
    for (int i=0;i<40;++i) o.add(pointers(c.fill(c.pose(c.idle(float(i)*.13f)))));
    return std::make_shared<const rig::Rig>(o.solve());
}
// One character in a dance.
struct Show {
    const Character &c;
    rig::Dancer dance;
    std::vector<std::vector<Affine>> out;
    Show(const Character &c,std::shared_ptr<const rig::Rig> rig,const motion::Skeleton &source):c(c),dance(std::move(rig),source) {}
    void frame(const motion::Pose &pose,float idle,rig::Cloth cloth,float seconds,bool fresh=false) {
        const auto game=c.fill(c.pose(c.idle(idle)));
        out=game;
        dance.step(pose,{},1,cloth,true,seconds,fresh);
        for (size_t s=0;s<game.size();++s) dance.see(s,game[s][0].m);
        for (size_t s=0;s<game.size();++s) dance.table(s,game[s][0].m,out[s][0].m);
    }
    const Affine &bone(int joint) const {
        for (size_t s=0;s<out.size();++s) for (size_t i=0;i<c.tables[s].size();++i) if (c.tables[s][i]==joint) return out[s][i];
        static const Affine none;
        return none;
    }
    Vec3 at(int joint) const {return rig::transform(bone(joint),c.joints[size_t(joint)].at);}
};
struct Depths {
    std::vector<float> all;
    void add(const std::vector<float> &d) {all.insert(all.end(),d.begin(),d.end());}
    float mean() const {double s{};for (const float d:all) s+=d;return float(s/double(std::max<size_t>(all.size(),1)));}
    float part(double p) {if (all.empty()) return 0;const auto k=size_t(double(all.size()-1)*p);std::nth_element(all.begin(),all.begin()+ptrdiff_t(k),all.end());return all[k];}
    float beyond(float cm) const {return float(std::count_if(all.begin(),all.end(),[&](float d) {return d>cm;}))/float(std::max<size_t>(all.size(),1))*100;}
};

int main(int argc,char **argv) {
    const bool verbose=argc>1 && std::string(argv[1])=="verbose";
    const auto source=motion::standard_skeleton();
    constexpr const char *names[]={"live","stable","frozen","swing"};

    // How deep skirts get into legs.
    auto list=styles();
    for (unsigned i=0;i<20;++i) list.push_back(random_style(i));
    for (const bool known:{true,false}) if (argc<3) {
        Depths total[4],apart;
        size_t edges{},torn[4]{};
        size_t links{},wrong{};
        size_t chains{},refused{};
        int people{};
        for (const auto &style:list) {
            if (!style.skirtChains && !style.coatTails) continue;
            const Character c(style);
            std::shared_ptr<const rig::Rig> rig;
            try {rig=known?std::make_shared<const rig::Rig>(truth(c)):solve(c);} catch (const std::exception &) {continue;}
            ++people;
            const Legs legs(c);
            const rig::Swing probe(*rig);
            chains+=probe.chains();refused+=probe.refused();
            const auto vmd=dance_motion(style.seed);
            const motion::Solver solver(source,vmd);
            motion::Pose pose;
            // Vertices of clothes and hair next to each other, which the swing must not pull apart.
            std::vector<std::pair<size_t,float>> pairs;
            std::vector<size_t> loose;
            for (size_t v=0;v+1<c.vertices.size();++v) {
                const auto hangs=[&](size_t i) {return c.joints[size_t(c.vertices[i].weights[0].first)].cloth;};
                if (!hangs(v)) continue;
                loose.push_back(v);
                const float l=math::distance(c.vertices[v].at,c.vertices[v+1].at);
                if (hangs(v+1) && l<5 && c.vertices[v].section==c.vertices[v+1].section) pairs.push_back({v,l});
            }
            std::unique_ptr<Show> model;
            if (!known) {
                model=std::make_unique<Show>(c,std::make_shared<const rig::Rig>(truth(c)),source);
                // Which bone hangs from which, against the truth.
                std::vector<int> joint(rig->bones.size(),-1);
                for (size_t s=0;s<rig->sections.size();++s) for (size_t i=0;i<rig->sections[s].bones.size();++i) joint[size_t(rig->sections[s].bones[i])]=c.tables[s][rig->sections[s].slots[i]];
                for (size_t b=0;b<joint.size();++b) if (joint[b]>=0 && c.joints[size_t(joint[b])].cloth && probe.moves(int(b))) {
                    const int up=c.joints[size_t(joint[b])].parent,p=rig->bones[b].parent;
                    if (up<0 || !c.joints[size_t(up)].cloth) continue;
                    ++links;
                    wrong+=p<0 || joint[size_t(p)]!=up;
                }
            }
            for (const int mode:{0,1,3}) {
                Show show(c,rig,source);
                Depths own;
                for (int f=0;f<480;++f) {
                    solver.evaluate(f/2.,pose);
                    show.frame(pose,float(f)/60,rig::Cloth(mode),1/60.f,f==0);
                    if (mode==3 && model) model->frame(pose,float(f)/60,rig::Cloth(mode),1/60.f,f==0);
                    if (f<30 || f%4) continue;
                    const auto shown=skin(c,show.out);
                    own.add(legs.depth(shown,[&](int j) {return show.at(j);}));
                    for (const auto &[v,l]:pairs) torn[mode]+=math::distance(shown[v],shown[v+1])>1.6f*l+1.5f;
                    edges+=mode?0:pairs.size();
                    if (mode!=3 || !model) continue;
                    const auto right=skin(c,model->out);
                    for (const auto v:loose) apart.all.push_back(math::distance(shown[v],right[v]));
                }
                if (verbose) std::cout<<"  "<<style.name<<" "<<names[mode]<<": mean "<<own.mean()<<", 95% "<<own.part(.95)<<", worst "<<own.part(1)<<", over 2 cm "<<own.beyond(2)<<"%\n";
                total[mode].add(own.all);
            }
        }
        std::cout<<people<<" skirts and coats on "<<(known?"true":"worked out")<<" skeletons, "<<chains<<" chains swing and "<<refused<<" do not\n";
        for (const int mode:{0,1,3}) std::cout<<"  in the legs, "<<names[mode]<<": mean "<<total[mode].mean()<<" cm, 95% below "<<total[mode].part(.95)<<" cm, 99% below "<<total[mode].part(.99)<<" cm, worst "
            <<total[mode].part(1)<<" cm, "<<total[mode].beyond(2)<<"% of the cloth deeper than 2 cm, "<<float(torn[mode])/float(std::max<size_t>(edges,1))*100<<"% of the edges pulled apart\n";
        CHECK(total[3].beyond(2)<total[0].beyond(2)*.6f && total[3].part(.99)<total[0].part(.99)*.7f);
        if (!known) {
            std::cout<<"  "<<wrong<<" of "<<links<<" links of the chains are wrong, and hair and clothes swing within "<<apart.mean()<<" cm of the true skeleton, 99% below "<<apart.part(.99)<<" cm\n";
            CHECK(apart.mean()<1.5f);
        }
    }

    // The same dance at other frame rates, and without one: then everything comes to rest where it hung.
    {
        const Character c(styles()[0]);
        const auto rig=solve(c);
        const auto vmd=dance_motion(21,480,24); // the random poses twice as far apart
        const motion::Solver solver(source,vmd);
        std::vector<int> tips;
        for (size_t j=0;j<c.joints.size();++j) if (c.joints[j].name.starts_with("Skirt") || c.joints[j].name.starts_with("Hair")) tips.push_back(int(j));
        const auto record=[&](int rate) {
            Show show(c,rig,source);
            motion::Pose pose;
            std::vector<std::vector<Vec3>> out;
            for (int f=0;f<=rate*6;++f) {
                const double time=double(f)/rate;
                solver.evaluate(time*30,pose);
                show.frame(pose,float(time),rig::Cloth::Swing,1/float(rate),f==0);
                if (f%(rate/6)==0) {
                    out.emplace_back();
                    for (const int j:tips) out.back().push_back(show.at(j)+rig::turn(show.bone(j),{0,0,-10}));
                }
            }
            return out;
        };
        const auto most=record(240);
        for (const int rate:{30,60,144,240}) {
            if (rate==240) continue;
            const auto now=record(rate==144?138:rate); // a multiple of six
            Depths off;
            for (size_t i=6;i<most.size();++i) for (size_t k=0;k<tips.size();++k) off.all.push_back(math::distance(now[i][k],most[i][k]));
            std::cout<<rate<<" frames a second against 240: bones off by "<<off.mean()<<" cm, 95% below "<<off.part(.95)<<" cm, worst "<<off.part(1)<<" cm\n";
            CHECK(off.mean()<1.5f && off.part(.95)<5);
        }
        Show show(c,rig,source);
        motion::Pose pose;
        float swung=0,length=0;
        std::vector<Vec3> last;
        std::vector<float> speeds;
        const auto still=[&] {
            std::vector<Vec3> now;
            for (const int j:tips) now.push_back(show.at(j));
            float most=0;
            for (size_t i=0;i<last.size();++i) most=std::max(most,math::distance(now[i],last[i])*60);
            last=now;
            return most;
        };
        for (int f=0;f<600;++f) {
            // Two seconds of dance, then the last pose. The game stands still as well.
            solver.evaluate(std::min(f,120)/2.,pose);
            show.frame(pose,2,rig::Cloth::Swing,1/60.f,f==0);
            const float speed=still();
            if (f<120) swung=std::max(swung,speed);
            if (f>=420) length=std::max(length,speed);
        }
        std::cout<<"bones move by up to "<<swung<<" cm a second in the dance, and by "<<length<<" five seconds after it\n";
        CHECK(length<.5f);
        // A jump of the clock and one of the whole body. Nothing flies away, and every bone keeps its length.
        float worst=0,stretched=0;
        const auto rest=[&](int j) {return math::distance(c.joints[size_t(j)].at,c.joints[size_t(c.joints[size_t(j)].parent)].at);};
        for (int f=0;f<600;++f) {
            solver.evaluate((f*37%240)/2.+(f/30%2)*60,pose);
            show.frame(pose,2,rig::Cloth::Swing,f%50==7?.3f:1/60.f,f%200==0);
            for (const int j:tips) {
                const int p=c.joints[size_t(j)].parent;
                const auto at=show.at(j),from=show.at(p);
                if (!std::isfinite(at.x+at.y+at.z)) {CHECK(!"finite");f=600;break;}
                worst=std::max(worst,math::distance(at,show.at(c.find(c.joints[size_t(j)].name.starts_with("Hair")?"Head":"Pelvis"))));
                if (c.joints[size_t(p)].cloth) stretched=std::max(stretched,std::abs(math::distance(at,from)-rest(j)));
            }
        }
        std::cout<<"with a new pose in every frame no bone is farther than "<<worst<<" cm from what it hangs from, and none stretches by more than "<<stretched<<" cm\n";
        CHECK(worst<110 && stretched<1);
        // Off and on again within a dance, and a fade from the game's pose.
        Show fade(c,rig,source);
        solver.evaluate(40,pose);
        const auto game=c.fill(c.pose(c.idle(1)));
        auto out=game;
        fade.dance.step(pose,{},0,rig::Cloth::Swing,true,1/60.f,true);
        for (size_t s=0;s<game.size();++s) fade.dance.see(s,game[s][0].m);
        for (size_t s=0;s<game.size();++s) fade.dance.table(s,game[s][0].m,out[s][0].m);
        const auto a=skin(c,out),b=skin(c,game);
        float start=0;
        for (size_t v=0;v<a.size();++v) start=std::max(start,math::distance(a[v],b[v]));
        std::cout<<"the fade starts within "<<start<<" cm of the game's pose\n";
        CHECK(start<.3f);
    }

    // What ends somewhere else, as a hose does, is bent far from the reference pose and stays with the game. So does a
    // chain whose joints are not clear.
    {
        const Character c(styles()[0]);
        auto r=truth(c);
        const auto bone=[&](const char *name) {
            const int j=c.find(name);
            for (const auto &s:r.sections) for (size_t i=0;i<s.slots.size();++i) if (c.tables[size_t(&s-r.sections.data())][s.slots[i]]==j) return int(s.bones[i]);
            return -1;
        };
        std::vector<rig::Swing::Place> body(r.bones.size());
        std::vector<rig::Swing::Goal> goals(r.bones.size());
        for (size_t i=0;i<body.size();++i) body[i].at=goals[i].at=r.bones[i].joint;
        const int hose=bone("Hair1_2"),below=bone("Hair1_4"),other=bone("Hair2_2");
        rig::Swing all(r);
        CHECK(all.moves(hose) && all.moves(below) && all.moves(other) && !all.refused());
        goals[size_t(hose)].turn=goals[size_t(bone("Hair1_3"))].turn=goals[size_t(below)].turn=math::axis_angle({1,0,0},75);
        all.step(1/60.f,body,goals,true);
        CHECK(!all.moves(hose) && !all.moves(below) && !all.moves(bone("Hair1_0")) && all.moves(other) && all.refused()==1);
        r.bones[size_t(other)].error=8;
        const rig::Swing fewer(r);
        CHECK(fewer.moves(hose) && !fewer.moves(other) && !fewer.moves(bone("Hair2_0")) && fewer.refused()==1);
    }

    // What four dancers cost, against the game's own clothes.
    {
        Style s;
        s.skirtChains=12;s.skirtBones=6;s.skirtLength=.45f;s.hairChains=8;s.hairBones=7;s.sleeveChains=3;s.seed=5;
        const Character c(s);
        const auto rig=std::make_shared<const rig::Rig>(truth(c));
        const auto vmd=dance_motion(3);
        const motion::Solver solver(source,vmd);
        const auto game=c.fill(c.pose(c.idle(1)));
        std::vector<Affine> out(256);
        double cost[4]{};
        for (const int mode:{0,1,3}) {
            std::vector<std::unique_ptr<rig::Dancer>> four;
            for (int i=0;i<4;++i) four.push_back(std::make_unique<rig::Dancer>(rig,source));
            std::vector<double> times;
            motion::Pose pose;
            for (int f=0;f<400;++f) {
                solver.evaluate(f/2.,pose);
                const auto begin=std::chrono::steady_clock::now();
                for (auto &d:four) {
                    d->step(pose,{},1,rig::Cloth(mode),true,1/60.f);
                    for (size_t q=0;q<game.size();++q) d->see(q,game[q][0].m);
                    for (size_t q=0;q<game.size();++q) d->table(q,game[q][0].m,out[0].m);
                }
                times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
            }
            std::sort(times.begin(),times.end());
            cost[mode]=times[times.size()/2];
        }
        std::cout<<"four dancers with "<<rig::Swing(*rig).joints()<<" swinging bones each: "<<cost[0]<<" ms a frame live, "<<cost[1]<<" stable, "<<cost[3]<<" on springs\n";
        CHECK(cost[3]-cost[0]<1);
    }
    if (failed) return 1;
    std::cout<<"swing checks passed\n";
}
