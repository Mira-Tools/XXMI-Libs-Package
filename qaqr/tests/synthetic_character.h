#pragma once
// Made-up characters with everything the rig solver has to cope with, posed and skinned the way UE 4 does it:
// every section has its own table of 3x4 matrices, sorted by the order of the skeleton, in single precision, and
// what lies behind the bones a section uses is left over from another one. Nothing here comes from a game.
#include "../../DirectX11/Mira/rig/rig.h"
#include <cstring>
#include <map>
#include <random>
#include <set>

namespace synthetic {
using namespace mira;
using math::Quat;
using math::Vec3;
using rig::Affine;

struct Style {
    std::string name="plain";
    float height=165,legs=.52f;       // cm, hip height over height
    float shoulder=.095f,hip=.05f;    // half widths over height
    float armAngle=45;                // below the horizontal in the reference pose
    float girth=1;
    float yaw=0;                      // 0 faces +Y
    int spines=3,armTwists=1,foreTwists=2,thighTwists=0;
    bool clavicleOnNeck=false,toes=true,clavicles=true,elbowHelpers=false,heels=false;
    int fingers=5,fingerBones=3;
    int skirtChains=0,skirtBones=0;float skirtLength=.2f;
    int hairChains=0,hairBones=0;bool twinTails=false;
    int sleeveChains=0,capeChains=0,tailBones=0,coatTails=0;
    bool breasts=false,face=true,ornaments=false,hidePelvis=false;
    bool clothFirst=false;            // clothes come before the limbs in the skeleton
    int sections=6;
    unsigned seed=1;
    float weightNoise=0;
    int wings=0;                      // feathers a side, spread like the fingers of a giant hand
    int ears=0;                       // chains on top of the head
    bool oneSided=false;              // armour on one arm and one leg only, a cape over one shoulder
    bool shuffled=false;              // children of a bone in no particular order
    bool scattered=false;             // sections cut across the body at random
    float jitter=0;                   // cm of noise on every bone of the animation, as compression leaves
    float liveliness=1;               // how much of the idle movement is there
};

struct Joint {std::string name;int parent=-1;Vec3 at{};Quat axes{0,0,0,1};bool cloth{},slides{};float loose=1;};
struct Vertex {Vec3 at;std::vector<std::pair<int,float>> weights;int section{};};

struct Character {
    Style style;
    std::vector<Joint> joints;
    std::vector<Vertex> vertices;
    rig::Mesh mesh;
    std::vector<rig::Range> ranges;
    std::vector<std::vector<int>> tables; // section slot -> joint
    std::vector<Affine> inverseReference; // RefBasesInvMatrix
    std::mt19937 random;
    Vec3 right{},front{};

    float roll(float a,float b) {return std::uniform_real_distribution<float>(a,b)(random);}
    int find(std::string_view name) const {for (size_t i=0;i<joints.size();++i) if (joints[i].name==name) return int(i);return -1;}
    int joint(std::string name,int parent,Vec3 at,bool cloth=false) {
        Joint j;
        j.name=std::move(name);j.parent=parent;j.at=at;j.cloth=cloth;
        const Vec3 axis{roll(-1,1),roll(-1,1),roll(-1,1)};
        j.axes=math::axis_angle(axis*(1/std::sqrt(dot(axis,axis)+1e-6f)),roll(-180,180));
        joints.push_back(j);
        return int(joints.size())-1;
    }
    static Vec3 lerp(Vec3 a,Vec3 b,float t) {return a+(b-a)*t;}
    static Vec3 unit(Vec3 v) {return v*(1/std::sqrt(dot(v,v)+1e-12f));}
    // A tube between two points. `hold` gives the weights at a ratio along it.
    template<class F> void tube(Vec3 a,Vec3 b,float ra,float rb,int section,int rings,int around,F hold,float squash=1) {
        const auto u=unit(b-a),x=unit(cross(u,std::abs(u.z)<.9f?Vec3{0,0,1}:Vec3{0,1,0})),y=cross(u,x);
        for (int i=0;i<rings;++i) for (int k=0;k<around;++k) {
            const float t=(float(i)+roll(.1f,.9f))/float(rings),angle=(float(k)+roll(0,1))*2*math::pi/float(around),r=(ra+(rb-ra)*t)*roll(.9f,1.1f);
            Vertex v;
            v.at=lerp(a,b,t)+x*(std::cos(angle)*r)+y*(std::sin(angle)*r*squash);
            v.section=section;
            v.weights=hold(t);
            vertices.push_back(std::move(v));
        }
    }
    explicit Character(Style s):style(std::move(s)),random(style.seed) {build();}
    // Not people: 1 walks on four legs, 2 is a bird with feathers for fingers, 3 a banner on a pole.
    Character(int beast,unsigned seed):random(seed) {style.name="beast "+std::to_string(beast);style.seed=seed;build_beast(beast);}
    void build();
    void build_beast(int kind);
    void finish();

    // Local turns on top of the reference pose, in component space axes, and movements in centimetres.
    struct Animation {std::map<int,Quat> turns;std::map<int,Vec3> moves;float time{};};
    std::vector<Affine> pose(const Animation &a) const;
    Animation idle(float seconds) const;
    Animation run(float seconds) const;
    std::vector<std::vector<Affine>> fill(const std::vector<Affine> &world) const;
};

inline void Character::build() {
    const float H=style.height,g=style.girth*H/165;
    const auto at=[&](float side,float ahead,float up) {return Vec3{-side,ahead,up};}; // faces +Y, so its left is +X
    const int skeletonRoot=joint("Root",-1,{0,0,0}),com=joint("Bip001",skeletonRoot,at(0,0,style.legs*H));
    const int pelvis=joint("Pelvis",com,at(0,0,style.legs*H+.01f*H));
    std::vector<int> spine;
    const float waist=(style.legs+.045f)*H,neckZ=.835f*H;
    for (int i=0;i<style.spines;++i) {
        const float t=float(i)/float(style.spines);
        spine.push_back(joint("Spine"+std::to_string(i),i?spine.back():pelvis,at(0,-.004f*H+.01f*H*std::sin(t*3),waist+(neckZ-waist-.02f*H)*t)));
    }
    const int chest=spine.back(),neck=joint("Neck",chest,at(0,-.006f*H,neckZ)),head=joint("Head",neck,at(0,.002f*H,neckZ+.045f*H));
    const float top=H-.015f*H;
    struct Side {int clavicle=-1,upper,fore,hand,thigh,calf,foot,toe=-1;std::vector<int> armTwist,foreTwist,thighTwist;Vec3 ankle,ball;};
    Side sides[2];
    std::vector<std::vector<int>> fingers[2];
    const auto cloth_before=[&](const auto &make) {if (style.clothFirst) make();};
    const auto cloth_after=[&](const auto &make) {if (!style.clothFirst) make();};
    // Clothes hang from chains.
    struct Chain {std::vector<int> bones;Vec3 end;int hold;};
    std::vector<Chain> skirt,hair,sleeves,cape,tail,coat;
    const auto chain=[&](const std::string &name,int parent,Vec3 from,Vec3 to,int count) {
        Chain c;
        c.hold=parent;
        for (int i=0;i<count;++i) c.bones.push_back(joint(name+"_"+std::to_string(i),i?c.bones.back():parent,lerp(from,to,float(i)/float(count)),true));
        c.end=to;
        return c;
    };
    const auto skirts=[&] {
        for (int i=0;i<style.skirtChains;++i) {
            const float a=(float(i)+.5f)*2*math::pi/float(style.skirtChains);
            const float x=std::cos(a),y=std::sin(a);
            skirt.push_back(chain("Skirt"+std::to_string(i),pelvis,at(x*.062f*H,y*.05f*H,waist-.01f*H),
                at(x*(.062f+.35f*style.skirtLength)*H,y*(.05f+.3f*style.skirtLength)*H,waist-style.skirtLength*H),style.skirtBones));
        }
        for (int i=0;i<style.coatTails;++i) {
            const float s=style.coatTails==1?0:(float(i)/float(style.coatTails-1)*2-1);
            coat.push_back(chain("Coat"+std::to_string(i),spine[0],at(s*.05f*H,-.05f*H,waist),at(s*.08f*H,-.09f*H,.2f*H),4));
        }
        if (style.tailBones) tail.push_back(chain("Tail",pelvis,at(0,-.05f*H,waist-.03f*H),at(0,-.3f*H,.2f*H),style.tailBones));
    };
    const auto hairs=[&] {
        for (int i=0;i<style.ears;++i) for (const float s:{-1.f,1.f})
            hair.push_back(chain((s<0?"EarL":"EarR")+std::to_string(i),head,at(s*(.02f+.02f*float(i))*H,0,.985f*H),at(s*(.03f+.03f*float(i))*H,0,1.06f*H),2));
        if (style.wings) for (const float s:{-1.f,1.f}) {
            const std::string w=s<0?"WingL":"WingR";
            cape.push_back(chain(w,chest,at(s*.03f*H,-.05f*H,.78f*H),at(s*.3f*H,-.12f*H,.9f*H),2));
            const int hand=cape.back().bones.back();
            for (int f=0;f<style.wings;++f) hair.push_back(chain(w+"Feather"+std::to_string(f),hand,at(s*.3f*H,-.12f*H,(.9f-.03f*float(f))*H),
                at(s*(.5f-.05f*float(f))*H,-.16f*H,(.95f-.14f*float(f))*H),3));
        }
        if (style.oneSided) cape.push_back(chain("Mantle",chest,at(.08f*H,-.03f*H,.82f*H),at(.13f*H,-.06f*H,.5f*H),4));
        for (int i=0;i<style.hairChains;++i) {
            const float a=math::pi+(float(i)+.5f)*math::pi/float(style.hairChains);
            hair.push_back(chain("Hair"+std::to_string(i),head,at(std::cos(a)*.045f*H,std::sin(a)*.045f*H,.94f*H),
                at(std::cos(a)*.07f*H,std::sin(a)*.075f*H,.74f*H),style.hairBones));
        }
        if (style.twinTails) for (const float s:{-1.f,1.f})
            hair.push_back(chain(s<0?"TailL":"TailR",head,at(s*.055f*H,-.02f*H,.95f*H),at(s*.16f*H,-.05f*H,.42f*H),6));
        if (style.capeChains) for (int i=0;i<style.capeChains;++i) {
            const float s=style.capeChains==1?0:(float(i)/float(style.capeChains-1)*2-1);
            cape.push_back(chain("Cape"+std::to_string(i),chest,at(s*.07f*H,-.045f*H,.80f*H),at(s*.12f*H,-.12f*H,.3f*H),5));
        }
    };
    cloth_before(hairs);
    cloth_before(skirts);
    for (int k=0;k<2;++k) {
        auto &d=sides[k];
        const float s=k?1.f:-1.f; // the left one first
        const std::string p=k?"R_":"L_";
        const float drop=style.armAngle*math::pi/180;
        const Vec3 along=at(s*std::cos(drop),-.03f,-std::sin(drop));
        const Vec3 shoulder=at(s*style.shoulder*H,-.004f*H,.815f*H);
        const Vec3 elbow=shoulder+along*(.155f*H),wrist=elbow+unit(along+at(0,.06f,0))*(.145f*H);
        const int hang=style.clavicleOnNeck?neck:chest;
        if (style.clavicles) d.clavicle=joint(p+"Clavicle",hang,at(s*.018f*H,.002f*H,.822f*H));
        d.upper=joint(p+"UpperArm",style.clavicles?d.clavicle:hang,shoulder);
        for (int i=0;i<style.armTwists;++i) d.armTwist.push_back(joint(p+"UpArmTwist"+std::to_string(i),d.upper,lerp(shoulder,elbow,(float(i)+.7f)/float(style.armTwists+1))));
        const auto sleeve=[&] {
            for (int i=0;i<style.sleeveChains;++i) {
                const float a=float(i)*2*math::pi/float(style.sleeveChains);
                const auto start=lerp(elbow,wrist,.55f)+Vec3{std::cos(a)*.02f*H,std::sin(a)*.02f*H,0};
                sleeves.push_back(chain(p+"Sleeve"+std::to_string(i),-2,start,start+at(s*.03f,-.02f,-.14f)*H,3));
                sleeves.back().hold=k;
            }
        };
        d.fore=int(joints.size());
        joint(p+"Forearm",d.upper,elbow);
        if (style.clothFirst) sleeve();
        for (int i=0;i<style.foreTwists;++i) d.foreTwist.push_back(joint(p+"ForeTwist"+std::to_string(i),d.fore,lerp(elbow,wrist,(float(i)+.6f)/float(style.foreTwists+.4f))));
        if (style.elbowHelpers) joint(p+"ElbowHelper",d.upper,elbow);
        d.hand=joint(p+"Hand",d.fore,wrist);
        const auto reach=unit(wrist-elbow),ahead=at(0,1,0)-reach*dot(at(0,1,0),reach);
        const auto palm=unit(cross(reach,unit(ahead))*(k?1.f:-1.f)); // out of the back of the hand
        for (int f=0;f<style.fingers;++f) {
            const float across=f?(.5f-float(f-1)/3.f)*.032f*H:.018f*H;
            const Vec3 base=f?wrist+reach*(.055f*H-std::abs(float(f)-2.3f)*.003f*H)+unit(ahead)*across:wrist+reach*(.015f*H)+unit(ahead)*across+palm*(-.004f*H);
            const Vec3 way=f?unit(reach-palm*.05f):unit(reach*.75f+unit(ahead)*.6f-palm*.25f);
            const float bone=(f==0?.017f:f==4?.013f:.017f)*H;
            std::vector<int> bones;
            for (int j=0;j<style.fingerBones;++j) bones.push_back(joint(p+"Finger"+std::to_string(f)+std::to_string(j),j?bones.back():d.hand,base+way*(bone*float(j))));
            fingers[k].push_back(bones);
        }
        if (!style.clothFirst) sleeve();
        for (auto &c:sleeves) if (c.hold==k) {joints[size_t(c.bones[0])].parent=d.fore;}
        for (auto &c:sleeves) if (c.hold==k) c.hold=100+d.fore;
        const Vec3 hip=at(s*style.hip*H,0,style.legs*H-.005f*H),knee=at(s*(style.hip*.85f)*H,.004f*H,style.legs*.53f*H);
        const float ankleZ=(style.heels?.085f:.048f)*H;
        d.ankle=at(s*style.hip*.8f*H,-.012f*H,ankleZ);
        d.ball=at(s*style.hip*.85f*H,.055f*H,.012f*H);
        d.thigh=joint(p+"Thigh",pelvis,hip);
        for (int i=0;i<style.thighTwists;++i) d.thighTwist.push_back(joint(p+"ThighTwist"+std::to_string(i),d.thigh,lerp(hip,knee,(float(i)+.6f)/float(style.thighTwists+.6f))));
        d.calf=joint(p+"Calf",d.thigh,knee);
        d.foot=joint(p+"Foot",d.calf,d.ankle);
        if (style.toes) d.toe=joint(p+"Toe",d.foot,d.ball);
    }
    for (auto &c:sleeves) if (c.hold>=100) c.hold-=100;
    cloth_after(hairs);
    cloth_after(skirts);
    std::vector<int> bust;
    if (style.breasts) for (const float s:{-1.f,1.f}) {
        bust.push_back(joint(s<0?"BreastL":"BreastR",chest,at(s*.035f*H,.03f*H,.745f*H),true));
        joints.back().slides=true;
    }
    std::vector<int> faceBones;
    if (style.face) {
        for (const float s:{-1.f,1.f}) faceBones.push_back(joint(s<0?"EyeL":"EyeR",head,at(s*.018f*H,.04f*H,.92f*H)));
        faceBones.push_back(joint("Jaw",head,at(0,.02f*H,.885f*H)));
    }
    int pouch=-1,pad=-1;
    std::vector<std::pair<int,float>> plates;
    if (style.oneSided) {
        plates.push_back({joint("PlateArm",sides[1].fore,lerp(joints[size_t(sides[1].fore)].at,joints[size_t(sides[1].hand)].at,.4f)+at(.02f*H,0,.01f*H)),4.f*g});
        plates.push_back({joint("PlateLeg",sides[0].thigh,at(-.1f*H,.01f*H,.36f*H)),6.f*g});
        plates.push_back({joint("Sheath",pelvis,at(-.1f*H,-.03f*H,.5f*H)),5.f*g});
    }
    if (style.ornaments) {
        pouch=joint("Pouch",sides[0].thigh,at(-.085f*H,.0f,.42f*H),true);
        pad=joint("ShoulderPad",sides[1].upper,at(.115f*H,0,.83f*H),false);
    }

    // Skin. Weights fade over the joints.
    enum {Face,Hair,Upper,Lower,Cloth,Extra};
    using W=std::vector<std::pair<int,float>>;
    const auto fade=[](float t,float edge,float width) {return std::clamp((t-edge)/width+.5f,0.f,1.f);};
    // Along a limb: the bone before the joint, the limb with its twists, the bone after it.
    const auto limb=[&](Vec3 a,Vec3 b,int before,const std::vector<int> &own,int next,float ra,float rb,int section,int rings,int around,float start=-.12f) {
        const float len=std::sqrt(dot(b-a,b-a));
        tube(a+(b-a)*start,b,ra,rb,section,rings,around,[&,len](float t) {
            const float x=start+t*(1-start);
            W w;
            const float in=fade(x,0,.22f),out=next>=0?fade(x,1,.16f):0;
            if (in<1) w.push_back({before,1-in});
            const float body=in*(1-out);
            const float s=std::clamp(x,0.f,.999f)*float(own.size());
            const int i=int(s);
            const float f=s-float(i);
            if (f>.7f && i+1<int(own.size())) {w.push_back({own[size_t(i)],body*(1-(f-.7f)/.6f)});w.push_back({own[size_t(i)+1],body*(f-.7f)/.6f});}
            else if (f<.3f && i>0) {w.push_back({own[size_t(i)],body*(.5f+f/.6f)});w.push_back({own[size_t(i)-1],body*(.5f-f/.6f)});}
            else w.push_back({own[size_t(i)],body});
            if (out>0) w.push_back({next,out});
            (void)len;
            return w;
        });
    };
    for (int k=0;k<2;++k) {
        const auto &d=sides[k];
        const auto S=joints[size_t(d.upper)].at,E=joints[size_t(d.fore)].at,Wr=joints[size_t(d.hand)].at;
        std::vector<int> up{d.upper},fo{d.fore};
        up.insert(up.end(),d.armTwist.begin(),d.armTwist.end());
        fo.insert(fo.end(),d.foreTwist.begin(),d.foreTwist.end());
        limb(S,E,d.clavicle>=0?d.clavicle:chest,up,d.fore,4.2f*g,3.3f*g,Upper,14,14);
        limb(E,Wr,up.back(),fo,d.hand,3.2f*g,2.2f*g,Upper,14,14);
        if (const int helper=find(std::string(k?"R_":"L_")+"ElbowHelper");helper>=0)
            tube(E-unit(Wr-E)*2*g,E+unit(Wr-E)*2*g,3.4f*g,3.4f*g,Upper,3,12,[&](float) {return W{{helper,.6f},{d.upper,.2f},{d.fore,.2f}};});
        const auto reach=unit(Wr-E);
        tube(Wr,Wr+reach*(.06f*H),2.4f*g,2.6f*g,Upper,6,14,[&](float t) {return t<.15f?W{{d.hand,.5f+t*3},{fo.back(),.5f-t*3}}:W{{d.hand,1.f}};},.45f);
        for (const auto &f:fingers[k]) for (size_t j=0;j<f.size();++j) {
            const auto a=joints[size_t(f[j])].at;
            const auto b=j+1<f.size()?joints[size_t(f[j+1])].at:a+(a-joints[size_t(f[j?j-1:j])].at);
            if (dot(b-a,b-a)<1e-6f) continue;
            const int before=j?f[j-1]:d.hand;
            tube(a-(b-a)*.15f,b,.75f*g,.65f*g,Upper,5,7,[&,before](float t) {return t<.25f?W{{f[j],.4f+t*2.4f},{before,.6f-t*2.4f}}:W{{f[j],1.f}};});
        }
        const auto Hp=joints[size_t(d.thigh)].at,K=joints[size_t(d.calf)].at,A=d.ankle;
        std::vector<int> th{d.thigh};
        th.insert(th.end(),d.thighTwist.begin(),d.thighTwist.end());
        limb(Hp,K,pelvis,th,d.calf,7.6f*g,4.8f*g,Lower,18,18);
        limb(K,A,th.back(),{d.calf},d.foot,4.8f*g,3.f*g,Lower,18,16);
        // The shoe reaches from the heel to the toes.
        const auto heel=Vec3{A.x,A.y-.018f*H,.012f*H},toeEnd=Vec3{d.ball.x,.0f,.012f*H}+at(0,.085f*H,0);
        tube(heel,toeEnd,2.8f*g,2.2f*g,Lower,14,14,[&](float t) {return d.toe>=0 && t>.72f?W{{d.toe,1.f}}:d.toe>=0 && t>.6f?W{{d.toe,.5f},{d.foot,.5f}}:W{{d.foot,1.f}};},.6f);
        tube(A,heel,2.9f*g,2.8f*g,Lower,5,12,[&](float) {return W{{d.foot,1.f}};});
        if (d.clavicle>=0) {
            const auto C=joints[size_t(d.clavicle)].at;
            tube(C,S,4.5f*g,4.4f*g,Upper,6,12,[&](float t) {return t<.4f?W{{chest,.6f-t},{d.clavicle,.4f+t}}:t>.8f?W{{d.clavicle,.6f},{d.upper,.4f}}:W{{d.clavicle,1.f}};});
        }
    }
    // Trunk.
    std::vector<int> column{pelvis};
    column.insert(column.end(),spine.begin(),spine.end());
    column.push_back(neck);
    column.push_back(head);
    for (size_t i=0;i+1<column.size();++i) {
        const auto a=i?joints[size_t(column[i])].at:joints[size_t(pelvis)].at-Vec3{0,0,.05f*H},b=joints[size_t(column[i+1])].at;
        const bool isNeck=column[i]==neck;
        const float ra=isNeck?3.6f*g:9.5f*g,rb=isNeck?3.4f*g:9.f*g;
        const int section=i==0?Lower:Upper;
        if (i==0 && style.hidePelvis) continue;
        tube(a,b,ra,rb,section,8,isNeck?14:26,[&,i](float t) {
            W w;
            const float low=i?fade(t,0,.5f):1,high=fade(t,1,.5f);
            if (low<1) w.push_back({column[i-1],1-low});
            w.push_back({column[i],low*(1-high)});
            if (high>0) w.push_back({column[i+1],high});
            return w;
        },isNeck?1.f:.7f);
    }
    const auto H0=joints[size_t(head)].at;
    tube(H0-Vec3{0,0,.01f*H},Vec3{H0.x,H0.y,top},.045f*H,.05f*H,Face,16,30,[&](float t) {return t<.12f?W{{head,.6f},{neck,.4f}}:W{{head,1.f}};});
    tube(H0+at(0,.035f*H,.01f*H),H0+at(0,.045f*H,.06f*H),.025f*H,.03f*H,Face,10,20,[&](float) {return W{{head,1.f}};});
    for (size_t i=0;i<faceBones.size();++i) {
        const auto p=joints[size_t(faceBones[i])].at;
        tube(p,p+at(0,.01f*H,0),.007f*H,.004f*H,Face,3,10,[&](float) {return i<2?W{{faceBones[i],1.f}}:W{{faceBones[i],.7f},{head,.3f}};});
    }
    for (const int b:bust) {
        const auto p=joints[size_t(b)].at;
        tube(p,p+at(0,.03f*H,0),4.5f*g,2.f*g,Upper,6,14,[&](float t) {return W{{b,.3f+.7f*t},{chest,.7f-.7f*t}};});
    }
    // Cloth: neighbouring chains share the panel between them, the hem of the top row belongs to the body.
    const auto panels=[&](const std::vector<Chain> &set,int hold,bool closed,int section) {
        for (size_t c=0;c<set.size();++c) {
            const size_t o=closed?(c+1)%set.size():c+1;
            const bool pair=o<set.size();
            const auto &a=set[c],&b=set[pair?o:c];
            const size_t count=a.bones.size();
            const auto point=[&](const Chain &q,float t) {
                const float s=t*float(count);
                const size_t i=std::min(size_t(s),count-1);
                const auto p=joints[size_t(q.bones[i])].at,e=i+1<count?joints[size_t(q.bones[i+1])].at:q.end;
                return lerp(p,e,s-float(i));
            };
            for (int row=0;row<int(count)*5;++row) for (int k=0;k<6;++k) {
                const float t=(float(row)+roll(0,1))/float(count*5),x=pair?(float(k)+roll(0,1))/6:0;
                Vertex v;
                v.at=lerp(point(a,t),point(b,t),x)+Vec3{roll(-.4f,.4f),roll(-.4f,.4f),0};
                if (!pair) v.at=v.at+Vec3{roll(-1.5f,1.5f)*g,roll(-.3f,.3f),0};
                v.section=section;
                const size_t i=std::min(size_t(t*float(count)),count-1);
                const float f=t*float(count)-float(i),up=f<.3f?.5f-f/.6f:0;
                for (const auto &[q,share]:{std::pair{&a,1-x},std::pair{&b,x}}) if (share>.01f) {
                    v.weights.push_back({q->bones[i],share*(1-up)});
                    if (up>0) v.weights.push_back({i?q->bones[i-1]:hold,share*up});
                }
                vertices.push_back(std::move(v));
            }
        }
    };
    panels(skirt,pelvis,true,Cloth);
    panels(cape,chest,false,Cloth);
    panels(coat,spine[0],false,Cloth);
    for (const auto *set:{&hair,&tail,&sleeves}) for (const auto &c:*set)
        for (size_t i=0;i<c.bones.size();++i) {
            const auto a=joints[size_t(c.bones[i])].at,b=i+1<c.bones.size()?joints[size_t(c.bones[i+1])].at:c.end;
            const int before=i?c.bones[i-1]:c.hold;
            tube(a,b,1.6f*g,1.2f*g,set==&hair?Hair:Extra,6,8,[&,before](float t) {return t<.3f?W{{c.bones[i],.5f+t*1.6f},{before,.5f-t*1.6f}}:W{{c.bones[i],1.f}};},.5f);
        }
    for (const auto &[b,r]:plates) {
        const auto p=joints[size_t(b)].at;
        tube(p-Vec3{0,0,1.5f*r},p+Vec3{0,0,1.5f*r},r*.7f,r,Extra,8,14,[&](float) {return W{{b,1.f}};},.4f);
    }
    // The hair cap.
    tube(Vec3{H0.x,H0.y,.93f*H},Vec3{H0.x,H0.y,H},.052f*H,.03f*H,Hair,8,24,[&](float) {return W{{head,1.f}};});
    for (const int b:{pouch,pad}) if (b>=0) {
        const auto p=joints[size_t(b)].at;
        tube(p-Vec3{0,0,2*g},p+Vec3{0,0,2*g},3*g,3*g,Extra,4,10,[&](float) {return W{{b,1.f}};});
    }
    if (style.yaw!=0) {
        const auto q=math::axis_angle({0,0,1},style.yaw);
        for (auto &j:joints) j.at=rotate(q,j.at);
        for (auto &v:vertices) v.at=rotate(q,v.at);
    }
    const auto q=math::axis_angle({0,0,1},style.yaw);
    right=rotate(q,Vec3{-1,0,0});
    front=rotate(q,Vec3{0,1,0});
    finish();
}

inline void Character::build_beast(int kind) {
    using W=std::vector<std::pair<int,float>>;
    const auto at=[&](float side,float ahead,float up) {return Vec3{-side,ahead,up};};
    const auto bone=[&](const std::string &name,int parent,Vec3 a,Vec3 b,float ra,float rb) {
        const int j=joint(name,parent,a);
        tube(a+(a-b)*.1f,b,ra,rb,int(joints.size())%3,10,12,[&](float t) {return parent>=0 && t<.25f?W{{j,.5f+2*t},{parent,.5f-2*t}}:W{{j,1.f}};});
        return j;
    };
    const auto leg=[&](const std::string &name,int parent,float s,float y,float hip) {
        const Vec3 a=at(s*12,y,hip),b=at(s*12,y+3,hip*.52f),c=at(s*12,y-4,hip*.1f);
        const int t=bone(name+"Thigh",parent,a,b,7,5),k=bone(name+"Calf",t,b,c,5,3);
        return bone(name+"Foot",k,c,at(s*12,y+8,2),4,4);
    };
    if (kind==1) {
        const int root=bone("Pelvis",-1,at(0,-45,95),at(0,-20,98),16,16);
        int b=root;
        for (int i=0;i<3;++i) b=bone("Spine"+std::to_string(i),b,at(0,-20+20*float(i),98),at(0,20*float(i),98),16,16);
        const int neck=bone("Neck",b,at(0,42,105),at(0,60,140),9,7);
        bone("Head",neck,at(0,60,140),at(0,85,135),8,5);
        for (const float s:{-1.f,1.f}) {leg(s<0?"L_":"R_",root,s,-45,90);leg(s<0?"FL_":"FR_",b,s,38,92);}
        int tail=root;
        for (int i=0;i<5;++i) tail=bone("Tail"+std::to_string(i),tail,at(0,-50-10*float(i),95-8*float(i)),at(0,-60-10*float(i),87-8*float(i)),3,2);
        for (int i=0;i<6;++i) bone("Mane"+std::to_string(i),neck,at(0,38+4*float(i),110+6*float(i)),at(0,30+4*float(i),108+6*float(i)),2,1);
    } else if (kind==2) {
        const int root=bone("Pelvis",-1,at(0,0,80),at(0,2,95),12,13),chest=bone("Spine0",root,at(0,2,95),at(0,6,118),14,12);
        const int neck=bone("Neck",chest,at(0,8,120),at(0,14,140),6,5);
        bone("Head",neck,at(0,14,140),at(0,28,146),6,3);
        for (const float s:{-1.f,1.f}) {
            const std::string p=s<0?"L_":"R_";
            leg(p,root,s*.7f,0,78);
            const Vec3 a=at(s*12,0,115),b=at(s*55,-8,135),c=at(s*105,-10,128);
            const int u=bone(p+"WingUpper",chest,a,b,5,4),f=bone(p+"WingFore",u,b,c,4,3),h=bone(p+"WingHand",f,c,at(s*130,-12,120),3,2);
            for (int i=0;i<5;++i) {
                const Vec3 from=at(s*(112+4*float(i)),-12,126-2*float(i)),to=at(s*(150-4*float(i)),-20,112-16*float(i));
                const int q=bone(p+"Feather"+std::to_string(i),h,from,Character::lerp(from,to,.5f),2,2);
                bone(p+"FeatherTip"+std::to_string(i),q,Character::lerp(from,to,.5f),to,2,1);
            }
        }
    } else {
        int b=bone("Pole",-1,at(0,0,0),at(0,0,200),3,3);
        for (int row=0;row<6;++row) for (int k=0;k<6;++k) bone("Cloth"+std::to_string(row)+std::to_string(k),b,at(10+12*float(k),0,190-20*float(row)),at(22+12*float(k),0,190-20*float(row)),4,4);
    }
    right={-1,0,0};front={0,1,0};
    finish();
}

inline void Character::finish() {
    // The skeleton's order is depth first. Children keep the order they were made in.
    std::vector<int> order;
    const auto visit=[&](auto &&self,int b) -> void {
        order.push_back(b);
        std::vector<int> next;
        for (size_t i=0;i<joints.size();++i) if (joints[i].parent==b) next.push_back(int(i));
        if (style.shuffled) std::shuffle(next.begin(),next.end(),random);
        for (const int c:next) self(self,c);
    };
    for (size_t i=0;i<joints.size();++i) if (joints[i].parent<0) visit(visit,int(i));
    std::vector<int> index(joints.size());
    for (size_t i=0;i<order.size();++i) index[size_t(order[i])]=int(i);
    std::vector<Joint> sorted;
    for (const int b:order) {
        auto j=joints[size_t(b)];
        if (j.parent>=0) j.parent=index[size_t(j.parent)];
        sorted.push_back(j);
    }
    joints=std::move(sorted);
    for (auto &v:vertices) for (auto &[b,w]:v.weights) {b=index[size_t(b)];w=std::max(0.f,w+roll(-1,1)*style.weightNoise);}
    if (style.scattered) {
        // Materials follow neither limbs nor clothes: seams run anywhere, and pieces appear in several sections.
        std::vector<Vec3> seeds;
        for (int i=0;i<style.sections;++i) seeds.push_back(vertices[size_t(roll(0,1)*.999f*float(vertices.size()))].at);
        for (auto &v:vertices) {
            float near=1e9f;
            for (size_t i=0;i<seeds.size();++i) if (const float d=math::distance(v.at,seeds[i]);d<near) {near=d;v.section=int(i);}
        }
    }
    // Fewer sections merge neighbours.
    for (auto &v:vertices) if (v.section>=style.sections) v.section=v.section%style.sections;
    std::stable_sort(vertices.begin(),vertices.end(),[](const Vertex &a,const Vertex &b) {return a.section<b.section;});
    int count=0;
    for (size_t i=0,was=0;i<vertices.size();++i) {
        const auto now=size_t(vertices[i].section);
        if (i && now!=was) ++count;
        was=now;
        vertices[i].section=count;
    }
    ++count;
    tables.resize(size_t(count));
    std::vector<std::set<int>> used(static_cast<size_t>(count));
    std::vector<std::vector<std::pair<int,uint8_t>>> packed;
    for (const auto &v:vertices) {
        std::map<int,float> sum;
        float total=0;
        for (const auto &[b,w]:v.weights) {sum[b]+=w;total+=w;}
        std::vector<std::pair<float,int>> list;
        for (const auto &[b,w]:sum) if (w/total>.004f) list.push_back({w/total,b});
        std::sort(list.rbegin(),list.rend());
        if (list.size()>8) list.resize(8);
        std::vector<std::pair<int,uint8_t>> out;
        int left=255;
        for (size_t i=list.size();i--;) {
            const int w=i?std::clamp(int(list[i].first*255+.5f),0,left):left;
            left-=w;
            if (w) out.push_back({list[i].second,uint8_t(w)});
        }
        for (const auto &[b,w]:out) used[size_t(v.section)].insert(b);
        packed.push_back(std::move(out));
    }
    for (int s=0;s<count;++s) tables[size_t(s)].assign(used[size_t(s)].begin(),used[size_t(s)].end());
    for (size_t i=0;i<vertices.size();++i) {
        const auto &table=tables[size_t(vertices[i].section)];
        std::array<uint16_t,8> bones{};
        std::array<uint8_t,8> weights{};
        for (size_t k=0;k<packed[i].size();++k) {
            bones[k]=uint16_t(std::lower_bound(table.begin(),table.end(),packed[i][k].first)-table.begin());
            weights[k]=packed[i][k].second;
        }
        mesh.positions.push_back(vertices[i].at);
        mesh.bones.push_back(bones);
        mesh.weights.push_back(weights);
    }
    for (size_t i=0;i<vertices.size();) {
        size_t end=i;
        while (end<vertices.size() && vertices[end].section==vertices[i].section) ++end;
        rig::Range r{uint32_t(mesh.indices.size()),0,0};
        for (size_t v=i;v+2<end;++v) for (const size_t k:{v,v+1,v+2}) mesh.indices.push_back(uint32_t(k));
        r.count=uint32_t(mesh.indices.size())-r.first;
        ranges.push_back(r);
        i=end;
    }
    for (const auto &j:joints) {
        Affine a;
        rig::invert(rig::placed(j.axes,{0,0,0},j.at),a);
        inverseReference.push_back(a);
    }
}

// Composes transforms the way UE does, in single precision, down to the matrix the shader gets.
inline std::vector<Affine> Character::pose(const Animation &a) const {
    std::vector<Quat> turns(joints.size());
    std::vector<Vec3> places(joints.size());
    std::vector<Affine> out(joints.size());
    std::minstd_rand noise(unsigned(a.turns.size()*977+size_t(std::abs(a.time)*1000)+1));
    std::uniform_real_distribution<float> shake(-style.jitter,style.jitter);
    const auto inverse=[](Quat q) {return Quat{-q.x,-q.y,-q.z,q.w};};
    for (size_t i=0;i<joints.size();++i) {
        const auto &j=joints[i];
        Quat local=j.axes;
        Vec3 move=j.at;
        if (j.parent>=0) {
            const auto &p=joints[size_t(j.parent)];
            local=math::normalize(inverse(p.axes)*j.axes);
            move=rotate(inverse(p.axes),j.at-p.at);
        }
        if (const auto it=a.turns.find(int(i));it!=a.turns.end()) {
            // The turn is given in component axes of the reference pose.
            const auto own=math::normalize(inverse(j.axes)*it->second*j.axes);
            local=math::normalize(local*own);
        }
        if (const auto it=a.moves.find(int(i));it!=a.moves.end())
            move=move+(j.parent>=0?rotate(inverse(joints[size_t(j.parent)].axes),it->second):it->second);
        if (style.jitter>0) move=move+Vec3{shake(noise),shake(noise),shake(noise)};
        if (j.parent>=0) {
            const auto &pt=turns[size_t(j.parent)];
            turns[i]=math::normalize(pt*local);
            places[i]=places[size_t(j.parent)]+rotate(pt,move);
        } else {turns[i]=local;places[i]=move;}
        out[i]=rig::mul(rig::placed(turns[i],{0,0,0},places[i]),inverseReference[i]);
    }
    return out;
}
inline Character::Animation Character::idle(float t) const {
    Animation a;
    a.time=t;
    const auto wave=[&](float speed,float phase) {return style.liveliness*std::sin(t*speed+phase);};
    if (style.name.starts_with("beast")) {
        for (size_t i=0;i<joints.size();++i) a.turns[int(i)]=math::normalize(math::axis_angle(right,4+6*wave(1.3f,float(i)))*math::axis_angle(front,5*wave(1.7f,float(i)*1.3f)));
        return a;
    }
    const auto turn=[&](const char *name,Vec3 axis,float degrees) {if (const int b=find(name);b>=0) a.turns[b]=math::normalize((a.turns.count(b)?a.turns[b]:Quat{0,0,0,1})*math::axis_angle(axis,degrees));};
    const Vec3 up{0,0,1};
    turn("Pelvis",up,2*wave(.6f,0));turn("Pelvis",right,1.5f*wave(.9f,1));
    a.moves[find("Pelvis")]=Vec3{.4f*wave(.7f,0),.3f*wave(.5f,1),-1.2f+.5f*wave(1.8f,0)};
    for (int i=0;i<style.spines;++i) turn(("Spine"+std::to_string(i)).c_str(),right,-2+1.2f*wave(1.8f,.3f*float(i)));
    turn("Neck",right,3+1.f*wave(1.1f,2));turn("Head",up,5*wave(.4f,.5f));turn("Head",right,-2+1.f*wave(1.1f,2.5f));
    for (int k=0;k<2;++k) {
        const std::string p=k?"R_":"L_";
        const float s=k?1.f:-1.f;
        const auto n=[&](const char *b) {return p+b;};
        const int upper=find(n("UpperArm")),fore=find(n("Forearm")),hand=find(n("Hand"));
        const auto arm=unit(joints[size_t(fore)].at-joints[size_t(upper)].at),lower=unit(joints[size_t(hand)].at-joints[size_t(fore)].at);
        const auto hinge=unit(cross(arm,front));
        const float hang=70-style.armAngle;
        turn(n("Clavicle").c_str(),front,s*(-3+1.f*wave(1.8f,.2f)));
        turn(n("UpperArm").c_str(),front,s*(hang+1.5f*wave(1.8f,float(k))));
        turn(n("UpperArm").c_str(),arm,6*s+2*wave(.8f,float(k)));
        turn(n("Forearm").c_str(),hinge,-(18+2.f*wave(1.3f,.4f+float(k))));
        const float roll=25*s+4*wave(.9f,float(k));
        turn(n("Hand").c_str(),lower,roll);
        turn(n("Hand").c_str(),hinge,-5+2*wave(1.f,1));
        for (int i=0;i<style.foreTwists;++i) turn(n(("ForeTwist"+std::to_string(i)).c_str()).c_str(),lower,roll*float(i+1)/float(style.foreTwists+1));
        for (int i=0;i<style.armTwists;++i) turn(n(("UpArmTwist"+std::to_string(i)).c_str()).c_str(),arm,-(6*s+2*wave(.8f,float(k)))*.4f);
        turn(n("ElbowHelper").c_str(),hinge,-(9+1.f*wave(1.3f,.4f+float(k))));
        const auto ahead=unit(front-lower*dot(front,lower));
        for (int f=0;f<style.fingers;++f) for (int j=0;j<style.fingerBones;++j)
            turn(n(("Finger"+std::to_string(f)+std::to_string(j)).c_str()).c_str(),ahead,s*(f?12.f+4*float(j)+2*float(f):6.f)+1.5f*wave(.7f,float(f)));
        turn(n("Thigh").c_str(),right,-3-2*s+1.f*wave(.7f,float(k)));turn(n("Thigh").c_str(),front,s*2.f);
        turn(n("Calf").c_str(),right,5+2*s+1.2f*wave(.7f,float(k)));
        turn(n("Foot").c_str(),right,-2+.5f*wave(.7f,float(k)));
        turn(n("Toe").c_str(),right,1.f);
    }
    for (size_t i=0;i<joints.size();++i) if (joints[i].cloth) {
        const float phase=float(i)*1.7f;
        a.turns[int(i)]=math::normalize(math::axis_angle(right,4+3*wave(1.4f,phase))*math::axis_angle(front,2.5f*wave(1.1f,phase*.7f)));
        if (joints[i].slides) a.moves[int(i)]=Vec3{0,0,.4f*wave(3.f,phase)};
    }
    if (const int b=find("Jaw");b>=0) turn("Jaw",right,2+2*wave(2.f,0));
    turn("EyeL",up,4*wave(.8f,0));turn("EyeR",up,4*wave(.8f,0));
    return a;
}
inline Character::Animation Character::run(float t) const {
    auto a=idle(t);
    const float w=t*9;
    const auto turn=[&](const std::string &name,Vec3 axis,float degrees) {if (const int b=find(name);b>=0) a.turns[b]=math::normalize((a.turns.count(b)?a.turns[b]:Quat{0,0,0,1})*math::axis_angle(axis,degrees));};
    const Vec3 up{0,0,1};
    a.moves[find("Pelvis")]=Vec3{0,0,-4+3*std::sin(2*w)};
    turn("Pelvis",up,8*std::sin(w));
    turn("Spine0",right,-8);turn("Spine0",up,-6*std::sin(w));
    for (int k=0;k<2;++k) {
        const std::string p=k?"R_":"L_";
        const float s=k?1.f:-1.f,c=std::sin(w+(k?math::pi:0));
        turn(p+"Thigh",right,-15+38*c);
        turn(p+"Calf",right,45+35*std::sin(w+(k?math::pi:0)+1.2f));
        turn(p+"Foot",right,12*c);
        turn(p+"UpperArm",right,-30*c);
        const auto arm=unit(joints[size_t(find(p+"Forearm"))].at-joints[size_t(find(p+"UpperArm"))].at);
        turn(p+"Forearm",unit(cross(arm,front)),-60);
        turn(p+"Toe",right,-10-10*c);
        turn(p+"UpperArm",up,s*5*c);
    }
    for (size_t i=0;i<joints.size();++i) if (joints[i].cloth) a.turns[int(i)]=math::normalize(math::axis_angle(right,-12+14*std::sin(w+float(i)))*a.turns[int(i)]);
    return a;
}
// The tables of the sections, 256 bones each, over what the last one left behind.
inline std::vector<std::vector<Affine>> Character::fill(const std::vector<Affine> &world) const {
    std::vector<std::vector<Affine>> out;
    std::vector<Affine> leftover(256);
    for (const auto &table:tables) {
        for (size_t i=0;i<table.size() && i<256;++i) leftover[i]=world[size_t(table[i])];
        out.push_back(leftover);
    }
    return out;
}

// Any mixture of the above.
inline Style random_style(unsigned seed) {
    std::mt19937 r(seed*7919+3);
    const auto real=[&](float a,float b) {return std::uniform_real_distribution<float>(a,b)(r);};
    const auto whole=[&](int a,int b) {return std::uniform_int_distribution<int>(a,b)(r);};
    const auto chance=[&](float p) {return real(0,1)<p;};
    Style s;
    s.name="random "+std::to_string(seed);
    s.seed=seed*31+7;
    s.height=real(125,205);s.legs=real(.48f,.57f);s.shoulder=real(.082f,.12f);s.hip=real(.04f,.058f);s.armAngle=chance(.2f)?0:real(20,60);s.girth=real(.8f,1.25f);
    s.yaw=chance(.75f)?0.f:float(whole(1,3))*90;
    s.spines=whole(2,4);s.armTwists=whole(0,2);s.foreTwists=whole(0,3);s.thighTwists=chance(.3f)?1:0;
    s.clavicleOnNeck=chance(.3f);s.toes=chance(.85f);s.clavicles=chance(.93f);s.elbowHelpers=chance(.3f);s.heels=chance(.4f);
    s.fingers=chance(.9f)?5:4;
    if (chance(.6f)) {s.skirtChains=whole(4,14);s.skirtBones=whole(2,7);s.skirtLength=real(.12f,.53f);}
    if (chance(.8f)) {s.hairChains=whole(1,8);s.hairBones=whole(2,7);}
    s.twinTails=chance(.3f);
    if (chance(.35f)) s.sleeveChains=whole(1,4);
    if (chance(.25f)) s.capeChains=whole(2,6);
    if (chance(.25f)) s.tailBones=whole(3,10);
    if (chance(.25f)) s.coatTails=whole(1,4);
    s.breasts=chance(.5f);s.face=chance(.8f);s.ornaments=chance(.4f);s.hidePelvis=chance(.15f);s.clothFirst=chance(.4f);
    s.sections=whole(2,8);s.weightNoise=chance(.5f)?.03f:0;
    if (chance(.15f)) s.wings=whole(3,5);
    if (chance(.2f)) s.ears=whole(1,2);
    s.oneSided=chance(.35f);s.shuffled=chance(.5f);s.scattered=chance(.4f);
    s.jitter=chance(.5f)?real(.002f,.02f):0;
    s.liveliness=real(.2f,1);
    return s;
}

inline std::vector<Style> styles() {
    std::vector<Style> all;
    Style s;
    s={};s.name="tall woman, long skirt, long hair";s.height=172;s.legs=.55f;s.shoulder=.088f;s.skirtChains=8;s.skirtBones=5;s.skirtLength=.45f;
    s.hairChains=6;s.hairBones=5;s.breasts=true;s.sleeveChains=3;s.seed=11;all.push_back(s);
    s={};s.name="small girl, short skirt, twin tails";s.height=138;s.legs=.49f;s.shoulder=.085f;s.armAngle=30;s.spines=2;s.skirtChains=10;s.skirtBones=2;s.skirtLength=.16f;
    s.twinTails=true;s.hairChains=3;s.hairBones=3;s.clothFirst=true;s.foreTwists=1;s.seed=12;all.push_back(s);
    s={};s.name="tall man, coat, cape";s.height=190;s.legs=.53f;s.shoulder=.115f;s.girth=1.15f;s.armAngle=0;s.coatTails=3;s.capeChains=4;s.clavicleOnNeck=true;s.thighTwists=1;
    s.elbowHelpers=true;s.yaw=90;s.seed=13;all.push_back(s);
    s={};s.name="woman, heels, tail, ornaments";s.height=165;s.armAngle=55;s.heels=true;s.tailBones=8;s.ornaments=true;s.breasts=true;s.hairChains=5;s.hairBones=4;s.spines=4;s.toes=false;
    s.weightNoise=.03f;s.seed=14;all.push_back(s);
    s={};s.name="floor-length dress, hidden hips";s.height=168;s.legs=.54f;s.skirtChains=12;s.skirtBones=7;s.skirtLength=.54f;s.hidePelvis=true;s.hairChains=4;s.hairBones=6;s.breasts=true;s.clothFirst=true;s.seed=15;all.push_back(s);
    s={};s.name="boy, few sections, no twists";s.height=150;s.legs=.5f;s.shoulder=.1f;s.armAngle=40;s.foreTwists=0;s.armTwists=0;s.sections=2;s.yaw=-90;s.hairChains=2;s.hairBones=2;s.spines=2;s.seed=16;all.push_back(s);
    s={};s.name="no clavicles, four fingers";s.height=158;s.clavicles=false;s.fingers=4;s.skirtChains=6;s.skirtBones=3;s.skirtLength=.22f;s.yaw=180;s.seed=17;all.push_back(s);
    return all;
}
}
