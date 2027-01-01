// Lets made-up characters dance on the rig that was worked out and on the true one, and compares the skin.
// with: Mira/rig/observe.cpp Mira/rig/solve.cpp Mira/rig/dancer.cpp Mira/motion/skeleton.cpp Mira/motion/retarget.cpp Mira/motion/contact.cpp Mira/motion/vmd.cpp
#include "synthetic_character.h"
#include "synthetic_motion.h"
#include "../../DirectX11/Mira/rig/dancer.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace synthetic;
using namespace mira;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";failed=true;}} while(0)

// The rig as the maker of the character knows it.
static rig::Rig truth(const Character &c) {
    using namespace rig;
    Rig r;
    r.right[0]=c.right.x;r.right[1]=c.right.y;
    r.height=c.style.height;
    std::vector<int> role(c.joints.size());
    const auto name=[&](const char *n,int k) {if (const int b=c.find(n);b>=0) role[size_t(b)]=k;};
    name("Pelvis",role::pelvis);name("Neck",role::neck);name("Head",role::head);
    for (int i=0;i<c.style.spines;++i) name(("Spine"+std::to_string(i)).c_str(),i==0?role::spine:c.style.spines==2?role::spine1:i==c.style.spines-1?role::spine2:
        i==(c.style.spines-1)/2+(c.style.spines>3?1:0)?role::spine1:role::torso);
    for (const bool left:{true,false}) {
        const std::string p=left?"L_":"R_";
        const auto part=[&](const char *n,role::Part k,int o=0) {name((p+n).c_str(),role::of(k,left,o));};
        part("Clavicle",role::clavicle);part("UpperArm",role::upperarm);part("Forearm",role::forearm);part("Hand",role::hand);
        part("Thigh",role::thigh);part("Calf",role::calf);part("Foot",role::foot);part("Toe",role::toe);
        for (int f=0;f<5;++f) for (int j=0;j<3;++j) part(("Finger"+std::to_string(f)+std::to_string(j)).c_str(),role::Part(role::finger+3*f),j);
    }
    std::vector<int> index(c.joints.size(),-1);
    for (int pass=0;pass<2;++pass) for (size_t i=0;i<c.joints.size();++i) {
        const auto &j=c.joints[i];
        if ((role[i]!=0)!=(pass==0)) continue;
        Bone b;
        b.role=role[i];
        b.joint=j.at;
        int up=j.parent;
        // Shoulders are carried by the chest, also in skeletons that hang them from the neck.
        if (c.style.clavicleOnNeck && up>=0 && c.joints[size_t(up)].name=="Neck" && j.name!="Head") up=c.joints[size_t(up)].parent;
        while (up>=0 && role[size_t(up)]==0) up=c.joints[size_t(up)].parent;
        if (pass==0) {b.parent=up<0?-1:index[size_t(up)];b.anchor=int(r.bones.size());}
        else {
            b.anchor=up<0?0:index[size_t(up)];
            b.parent=j.parent>=0 && index[size_t(j.parent)]>=0?index[size_t(j.parent)]:b.anchor;
            const bool plate=j.name.find("Plate")==0 || j.name=="Sheath" || j.name=="ShoulderPad";
            b.kind=j.cloth?Kind::Cloth:plate?Kind::Rigid:Kind::Face;
            const std::string side=j.name.substr(0,2);
            const auto of=[&](const char *n) {return index[size_t(c.find(side+n))];};
            if (const auto at=j.name.find("ForeTwist");at!=j.name.npos) {b.kind=Kind::Twist;b.second=of("Hand");b.share=float(j.name.back()-'0'+1)/float(c.style.foreTwists+1);}
            else if (j.name.find("UpArmTwist")!=j.name.npos) {b.kind=Kind::Twist;b.second=b.anchor;b.share=-.4f;}
            else if (j.name.find("ThighTwist")!=j.name.npos) {b.kind=Kind::Twist;b.second=b.anchor;b.share=0;}
            else if (j.name.find("Helper")!=j.name.npos) {b.kind=Kind::Blend;b.second=of("Forearm");b.share=.5f;b.joint=c.joints[size_t(c.find(side+"Forearm"))].at;}
        }
        index[i]=int(r.bones.size());
        r.bones.push_back(b);
    }
    for (size_t s=0;s<c.tables.size();++s) {
        Section q;
        q.range=c.ranges[s];
        for (size_t i=0;i<c.tables[s].size();++i) {q.slots.push_back(uint16_t(i));q.bones.push_back(int16_t(index[size_t(c.tables[s][i])]));}
        r.sections.push_back(std::move(q));
    }
    return r;
}
static std::vector<Vec3> skin(const Character &c,const std::vector<std::vector<Affine>> &tables) {
    std::vector<Vec3> out(c.vertices.size());
    for (size_t v=0;v<out.size();++v) {
        const auto &table=tables[size_t(c.vertices[v].section)];
        for (size_t k=0;k<8;++k) if (const float w=c.mesh.weights[v][k]/255.f;w>0) out[v]=out[v]+rig::transform(table[c.mesh.bones[v][k]],c.mesh.positions[v])*w;
    }
    return out;
}

int main(int argc,char **argv) {
    // The build passes the path of the runtime, by hand it is the number of random characters.
    if (argc>1 && !isdigit(static_cast<unsigned char>(argv[1][0]))) argc=1;
    bool failed{};
    const auto source=motion::standard_skeleton();
    double sum{},worst{},handWorst{},footWorst{},gapWorst{},stretchWorst{};
    std::string gapAt;
    std::vector<float> errors;
    size_t vertices{};
    auto list=styles();
    const int many=argc>1?std::atoi(argv[1]):20;
    for (int i=0;i<many;++i) list.push_back(random_style(unsigned(i)));
    if (argc>2) list={random_style(unsigned(std::atoi(argv[2])))};
    for (const auto &style:list) {
        const Character c(style);
        std::vector<rig::Shape> shapes;
        for (const auto &r:c.ranges) shapes.push_back(rig::measure(c.mesh,r));
        rig::Observer o(shapes);
        const auto tablesAt=[&](float t) {return c.fill(c.pose(c.idle(t)));};
        const auto pointers=[](const std::vector<std::vector<Affine>> &t) {std::vector<const float *> p;for (const auto &q:t) p.push_back(q[0].m);return p;};
        for (int i=0;i<40;++i) o.add(pointers(tablesAt(float(i)*.13f)));
        std::shared_ptr<const rig::Rig> found;
        try {found=std::make_shared<const rig::Rig>(o.solve());} catch (const std::exception &e) {std::cout<<style.name<<": refused, "<<e.what()<<"\n";continue;}
        const auto real=std::make_shared<const rig::Rig>(truth(c));
        rig::Dancer dance(found,source),model(real,source);
        const auto vmd=dance_motion(style.seed);
        const motion::Solver solver(source,vmd);
        motion::Pose pose;
        std::vector<std::vector<Affine>> last,lastOut;
        double characterWorst{};
        std::string where;
        for (int f=0;f<60;++f) {
            const auto game=tablesAt(6+float(f)/30);
            solver.evaluate(f*4,pose);
            auto out=game,want=game;
            for (auto *d:{&dance,&model}) {
                d->step(pose,{},1,rig::Cloth::Live,true,1/30.f);
                for (size_t s=0;s<game.size();++s) d->see(s,game[s][0].m);
            }
            for (size_t s=0;s<game.size();++s) {dance.table(s,game[s][0].m,out[s][0].m);model.table(s,game[s][0].m,want[s][0].m);}
            // What the frame before is given for the motion vectors is what it showed.
            if (f) for (size_t s=0;s<game.size();++s) {
                auto again=last[s];
                dance.before(s,last[s][0].m,again[0].m);
                for (size_t i=0;i<c.tables[s].size();++i) for (int k=0;k<12;++k) if (std::abs(again[i].m[k]-lastOut[s][i].m[k])>1e-3f) {
                    CHECK(!"last frame's table differs");
                    s=game.size()-1;i=c.tables[s].size()-1;
                    break;
                }
            }
            last=game;lastOut=out;
            const auto a=skin(c,out),b=skin(c,want);
            for (size_t v=0;v<a.size();++v) {
                const float e=math::distance(a[v],b[v]);
                sum+=e;++vertices;
                errors.push_back(e);
                if (e>characterWorst) {
                    characterWorst=e;
                    where=c.joints[size_t(c.vertices[v].weights[0].first)].name;
                    if (argc>2) {
                        std::cout<<"frame "<<f<<" off "<<e;
                        const auto s=size_t(c.vertices[v].section);
                        for (size_t k=0;k<8;++k) if (c.mesh.weights[v][k]) {
                            const auto slot=c.mesh.bones[v][k];
                            std::cout<<", "<<c.joints[size_t(c.tables[s][slot])].name<<" "<<int(c.mesh.weights[v][k])<<" off "<<math::distance(rig::transform(out[s][slot],c.mesh.positions[v]),rig::transform(want[s][slot],c.mesh.positions[v]));
                        }
                        std::cout<<"\n";
                    }
                }
            }
            // Hands and feet land where the true rig puts them, limbs keep their length, joints stay closed.
            for (const bool left:{true,false}) {
                using namespace rig::role;
                const auto at=[&](const rig::Dancer &d,Part p) {return d.place(d.shape().find(of(p,left)));};
                handWorst=std::max<double>(handWorst,math::distance(at(dance,hand),at(model,hand)));
                footWorst=std::max<double>(footWorst,math::distance(at(dance,foot),at(model,foot)));
                const auto rest=[&](Part p) {return found->bones[size_t(found->find(of(p,left)))].joint;};
                for (const auto &[x,y]:{std::pair{upperarm,forearm},std::pair{forearm,hand},std::pair{thigh,calf},std::pair{calf,foot}})
                    stretchWorst=std::max<double>(stretchWorst,std::abs(math::distance(at(dance,x),at(dance,y))-math::distance(rest(x),rest(y))));
            }
            // Where two bones meet in truth, both of them must still agree.
            std::vector<const Affine *> shown(c.joints.size());
            for (size_t s=0;s<out.size();++s) for (size_t i=0;i<c.tables[s].size();++i) shown[size_t(c.tables[s][i])]=&out[s][i];
            for (size_t j=0;j<c.joints.size();++j) {
                const int p=c.joints[j].parent;
                if (c.style.clavicleOnNeck && c.joints[j].name.find("Clavicle")!=std::string::npos) continue;
                if (c.joints[j].cloth || c.joints[j].name.find("Eye")==0 || p<0 || !shown[j] || !shown[size_t(p)]) continue;
                const double gap=math::distance(rig::transform(*shown[j],c.joints[j].at),rig::transform(*shown[size_t(p)],c.joints[j].at));
                if (gap>gapWorst) {gapWorst=gap;gapAt=c.joints[j].name+" of "+style.name;}
            }
        }
        if (argc>2) for (size_t b=0;b<found->bones.size();++b) {
            int slot=-1,joint=-1;
            for (size_t s=0;s<found->sections.size() && slot<0;++s) for (size_t i=0;i<found->sections[s].bones.size();++i) if (size_t(found->sections[s].bones[i])==b) {slot=int(i);joint=c.tables[s][found->sections[s].slots[i]];break;}
            const auto &q=found->bones[b];
            const auto name=[&](int o) -> std::string {
                for (size_t s=0;s<found->sections.size();++s) for (size_t i=0;i<found->sections[s].bones.size();++i) if (found->sections[s].bones[i]==o) return c.joints[size_t(c.tables[s][found->sections[s].slots[i]])].name;
                return "-";
            };
            const auto &t=c.joints[size_t(joint)];
            std::cout<<"  "<<t.name<<" <- "<<name(q.parent)<<" with "<<name(q.anchor)<<" kind "<<int(q.kind)<<" share "<<q.share<<" joint off "<<math::distance(q.joint,t.at)<<"\n";
        }
        if (characterWorst>4) std::cout<<style.name<<": skin off by up to "<<characterWorst<<" cm at "<<where<<"\n";
        worst=std::max(worst,characterWorst);
    }
    std::nth_element(errors.begin(),errors.begin()+ptrdiff_t(errors.size()*99/100),errors.end());
    const float most=errors[errors.size()*99/100];
    std::cout<<"skin against the true rig: mean "<<sum/double(vertices)<<" cm, 99% below "<<most<<" cm, worst "<<worst<<" cm; hands within "<<handWorst<<" cm, feet within "<<footWorst
             <<" cm, joints open by at most "<<gapWorst<<" cm at "<<gapAt<<", limbs stretch by "<<stretchWorst<<" cm\n";
    CHECK(sum/double(vertices)<.2 && most<1.5 && handWorst<1 && footWorst<1 && stretchWorst<.01);

    // What the motion says is what happens: a squat lowers the hips and leaves the feet, a kick lifts one foot, a step
    // aside goes to the dancer's own side, and the hand goes up with the arm.
    {
        const Character c(styles()[0]);
        const auto shared=std::make_shared<const rig::Rig>(truth(c));
        rig::Dancer d(shared,source);
        const auto game=c.fill(c.pose(c.idle(0)));
        std::vector<Affine> out(256);
        const auto show=[&](const motion::Vmd &v,const motion::Transform &stage={}) {
            const motion::Solver solver(source,v);
            motion::Pose p;
            solver.evaluate(0,p);
            d.step(p,stage,1,rig::Cloth::Live,true,1/60.f,true);
            for (size_t q=0;q<game.size();++q) d.see(q,game[q][0].m);
            for (size_t q=0;q<game.size();++q) d.table(q,game[q][0].m,out[0].m);
        };
        const auto at=[&](int r) {return d.place(shared->find(r));};
        const auto key=[](motion::Vmd &v,const char *bone,Vec3 p,Quat q={0,0,0,1}) {v.bones[bone].keys.push_back({0,p,q,{}});};
        using namespace rig::role;
        show({});
        const auto hips=at(pelvis),leftFoot=at(of(foot,true)),rightFoot=at(of(foot,false)),leftHand=at(of(hand,true));
        const auto rest=[&](int r) {return shared->bones[size_t(shared->find(r))].joint;};
        CHECK(math::distance(leftFoot,rest(of(foot,true)))<.5f && math::distance(hips,rest(pelvis))<.5f);
        motion::Vmd squat;
        key(squat,"センター",{0,-3,0});
        show(squat);
        CHECK(std::abs(at(pelvis).z-(hips.z-3*d.unit()))<.1f && math::distance(at(of(foot,true)),leftFoot)<.5f);
        CHECK(dot(at(of(calf,true))-at(of(thigh,true)),c.front)>5); // knees forward
        motion::Vmd kick;
        key(kick,"左足ＩＫ",{0,5,-5});
        show(kick);
        CHECK(std::abs(at(of(foot,true)).z-leftFoot.z-5*d.unit())<.5f && dot(at(of(foot,true))-leftFoot,c.front)>4*d.unit() && math::distance(at(of(foot,false)),rightFoot)<.5f);
        motion::Vmd step;
        key(step,"全ての親",{4,0,0}); // the model's left
        show(step);
        CHECK(std::abs(dot(at(pelvis)-hips,c.right)+4*d.unit())<.5f);
        motion::Vmd wave;
        key(wave,"左腕",{},math::euler(0,0,90)); // up, seen from the front
        show(wave);
        CHECK(at(of(hand,true)).z>leftHand.z+50);
        show({},{{1,.5f,2},math::axis_angle({0,1,0},90)});
        CHECK(std::abs(at(pelvis).z-hips.z-50)<.1f && dot(at(of(foot,true))-at(of(foot,false)),c.front)>0); // turned to its right, the left foot is ahead
    }

    // A fade starts at the game's own pose, and the three ways to treat clothes differ in how much is left of its sway.
    {
        const Character c(styles()[0]);
        std::vector<rig::Shape> shapes;
        for (const auto &r:c.ranges) shapes.push_back(rig::measure(c.mesh,r));
        rig::Observer o(shapes);
        for (int i=0;i<40;++i) {
            const auto tables=c.fill(c.pose(c.idle(float(i)*.13f)));
            std::vector<const float *> list;
            for (const auto &q:tables) list.push_back(q[0].m);
            o.add(list);
        }
        const auto found=std::make_shared<const rig::Rig>(o.solve());
        const auto vmd=dance_motion(7);
        const motion::Solver solver(source,vmd);
        motion::Pose pose;
        const int hair=c.find("Hair1_3"),head=c.find("Head");
        size_t section=0;
        while (std::find(c.tables[section].begin(),c.tables[section].end(),hair)==c.tables[section].end()) ++section;
        const auto slot=[&](int j) {return size_t(std::find(c.tables[section].begin(),c.tables[section].end(),j)-c.tables[section].begin());};
        CHECK(slot(head)<c.tables[section].size());
        double sway[3]{};
        float start=0;
        for (const int mode:{0,1,2}) {
            rig::Dancer d(found,source);
            Vec3 low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};
            for (int f=0;f<600;++f) {
                const auto game=c.fill(c.pose(c.idle(float(f)/60)));
                auto out=game;
                solver.evaluate(f%240,pose);
                d.step(pose,{},f==0?0.f:1.f,rig::Cloth(mode),false,1/60.f,f==0);
                for (size_t q=0;q<game.size();++q) d.see(q,game[q][0].m);
                for (size_t q=0;q<game.size();++q) d.table(q,game[q][0].m,out[q][0].m);
                if (!f) {
                    const auto a=skin(c,out),b=skin(c,game);
                    for (size_t v=0;v<a.size();++v) start=std::max(start,math::distance(a[v],b[v]));
                    continue;
                }
                if (f<300) continue;
                Affine back;
                rig::invert(out[section][slot(head)],back);
                const auto at=rig::transform(back,rig::transform(out[section][slot(hair)],c.joints[size_t(hair)].at+Vec3{0,0,-10}));
                low={std::min(low.x,at.x),std::min(low.y,at.y),std::min(low.z,at.z)};
                high={std::max(high.x,at.x),std::max(high.y,at.y),std::max(high.z,at.z)};
            }
            sway[mode]=math::distance(low,high);
        }
        std::cout<<"a lock of hair sways "<<sway[0]<<" cm live, "<<sway[1]<<" cm stable, "<<sway[2]<<" cm frozen; the fade starts within "<<start<<" cm of the game's pose\n";
        CHECK(start<.3f && sway[0]>.3 && sway[1]<sway[0]*.6 && sway[2]<.02);
    }

    // Four dancers, five sections of 200 bones each: what a frame costs.
    Style s;
    s.skirtChains=12;s.skirtBones=8;s.skirtLength=.5f;s.hairChains=8;s.hairBones=9;s.sleeveChains=2;s.breasts=true;s.seed=5;
    const Character c(s);
    auto r=truth(c);
    // Every section uses 200 bones of all.
    r.sections.assign(5,{});
    for (size_t q=0;q<5;++q) for (int i=0;i<200;++i) {r.sections[q].slots.push_back(uint16_t(i));r.sections[q].bones.push_back(int16_t((size_t(i)+q*13)%r.bones.size()));}
    const auto shared=std::make_shared<const rig::Rig>(r);
    const auto world=c.pose(c.idle(1));
    std::vector<std::vector<Affine>> tables(5,std::vector<Affine>(256));
    for (auto &t:tables) for (size_t i=0;i<256;++i) t[i]=world[i%world.size()];
    const auto vmd=dance_motion(3);
    const motion::Solver solver(source,vmd);
    std::vector<std::unique_ptr<rig::Dancer>> four;
    for (int i=0;i<4;++i) four.push_back(std::make_unique<rig::Dancer>(shared,source));
    std::vector<Affine> out(256);
    for (const auto mode:{rig::Cloth::Live,rig::Cloth::Stable,rig::Cloth::Frozen}) {
        std::vector<double> times;
        motion::Pose pose;
        for (int f=0;f<400;++f) {
            const auto begin=std::chrono::steady_clock::now();
            for (auto &d:four) {
                solver.evaluate(f,pose);
                d->step(pose,{},1,mode,true,1/60.f);
                for (size_t q=0;q<5;++q) d->see(q,tables[q][0].m);
                for (size_t q=0;q<5;++q) d->table(q,tables[q][0].m,out[0].m);
            }
            times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
        }
        std::sort(times.begin(),times.end());
        std::cout<<"four dancers, 20 tables of 200 bones, cloth "<<(mode==rig::Cloth::Live?"live":mode==rig::Cloth::Stable?"stable":"frozen")<<": "<<times[times.size()/2]<<" ms a frame, 95% below "<<times[times.size()*95/100]<<" ms\n";
        CHECK(times[times.size()/2]<.3);
    }
    if (failed) return 1;
    std::cout<<"dance checks passed\n";
}
