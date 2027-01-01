// Works out the rigs of made-up characters from their tables and compares them with the truth.
// with: Mira/rig/observe.cpp Mira/rig/solve.cpp Mira/rig/store.cpp
#include "synthetic_character.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace synthetic;
using namespace mira;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";failed=true;}} while(0)

static std::string truth(int r) {
    using namespace rig::role;
    if (r==pelvis) return "Pelvis";
    if (r==neck) return "Neck";
    if (r==head) return "Head";
    if (r<first) return "Spine";
    const std::string p=left(r)?"L_":"R_";
    const int q=part(r);
    if (q>=finger && q<finger+15) return p+"Finger"+std::to_string((q-finger)/3)+std::to_string((q-finger)%3);
    if (q>=foretwist) return p+"ForeTwist"+std::to_string(q-foretwist);
    if (q>=armtwist) return p+"UpArmTwist"+std::to_string(q-armtwist);
    constexpr const char *names[]={"Clavicle","UpperArm","Forearm","Hand"},*lower[]={"Thigh","Calf","Foot","Toe"};
    return p+(q<4?names[q]:lower[q-thigh]);
}

int main(int argc,char **argv) {
    // The build passes the path of the runtime, by hand it is the number of random characters.
    if (argc>1 && !isdigit(static_cast<unsigned char>(argv[1][0]))) argc=1;
    bool failed{};
    int refused{};
    bool reported{};
    double worstMain{},sumMain{},sumFinger{};
    int mains{},fingerCount{},wrong{},missing{},named{};
    const auto run=[&](const Style &style,bool moving,bool report) -> bool {
        const bool random=style.name.starts_with("random");
        const Character c(style);
        int told{};
        const auto tell=[&](const std::string &what) {if (report && told++<4) std::cout<<"  "<<what<<"\n";};
        std::vector<rig::Shape> shapes;
        for (const auto &r:c.ranges) shapes.push_back(rig::measure(c.mesh,r));
        rig::Observer o(shapes);
        for (int i=0;i<40;++i) {
            const float t=float(i)*.13f;
            const auto tables=c.fill(c.pose(moving?c.run(t):c.idle(t)));
            std::vector<const float *> list;
            for (const auto &q:tables) list.push_back(q[0].m);
            o.add(list);
        }
        const auto begin=std::chrono::steady_clock::now();
        rig::Rig r;
        std::string seen;
        try {
            r=o.solve(&seen);
            if (reported) std::cout<<seen;
        } catch (const std::exception &e) {
            if (reported) std::cout<<seen;
            if (report) std::cout<<style.name<<(moving?" (run)":" (idle)")<<": refused, "<<e.what()<<"\n";
            if (!random) failed=true;
            ++refused;
            return false;
        }
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        // Which bone is it really? The one whose table entry it shows.
        std::vector<int> real(r.bones.size(),-1);
        for (size_t s=0;s<r.sections.size();++s) for (size_t i=0;i<r.sections[s].slots.size();++i)
            real[size_t(r.sections[s].bones[i])]=c.tables[s][r.sections[s].slots[i]];
        double worst{},finger{};
        int bad{},absent{},fingers{};
        std::string at;
        for (size_t b=0;b<r.bones.size();++b) {
            const int k=r.bones[b].role;
            if (k==rig::role::none || k==rig::role::torso) continue;
            ++named;
            const auto want=truth(k);
            const auto &got=c.joints[size_t(real[b])];
            // Which twist bone comes first does not matter, and armour on the shoulder counts as one that never twists.
            const bool upper=rig::role::part(k)>=rig::role::armtwist && rig::role::part(k)<rig::role::foretwist &&
                (got.name.find("UpArmTwist")!=got.name.npos || got.name=="ShoulderPad");
            if (!upper && got.name.compare(0,want.size(),want)!=0) {
                ++bad;
                tell(rig::role::label(k)+" is really "+got.name);
                continue;
            }
            if (k==rig::role::pelvis) continue;
            const double off=math::distance(got.at,r.bones[b].joint);
            const int part=rig::role::part(k);
            if (part>=rig::role::finger && part<rig::role::finger+15) {finger+=off;++fingers;sumFinger+=off;++fingerCount;}
            else if (part<rig::role::armtwist) {
                sumMain+=off;++mains;
                if (off>worst) {worst=off;at=got.name;}
            }
        }
        for (const auto &j:c.joints) {
            if (j.cloth || j.name=="Root" || j.name=="Bip001") continue;
            bool found{};
            for (size_t b=0;b<r.bones.size();++b) found|=real[b]==c.find(j.name) && r.bones[b].role!=rig::role::none;
            const bool body=j.name.find("Eye")==j.name.npos && j.name!="Jaw" && j.name.find("Twist")==j.name.npos && j.name.find("Helper")==j.name.npos && j.name!="ShoulderPad" && j.name.find("Plate")!=0 && j.name!="Sheath" && !(style.hidePelvis && j.name=="Pelvis");
            if (body && !found) {++absent;tell("missing "+j.name);}
        }
        // Clothes and hair follow the bone they hang from.
        int astray{};
        for (size_t b=0;b<r.bones.size();++b) if (r.bones[b].role==rig::role::none) {
            int p=real[b];
            const int anchor=real[size_t(r.bones[b].anchor)];
            for (;p>=0 && p!=anchor;p=c.joints[size_t(p)].parent) {}
            // A helper halfway across a joint belongs to both sides of it.
            if (p<0 && c.joints[size_t(real[b])].name.find("Helper")!=std::string::npos) continue;
            if (p<0) {++astray;tell(c.joints[size_t(real[b])].name+" follows "+c.joints[size_t(anchor)].name);}
        }
        const double facing=dot(r.front(),c.front);
        const bool good=facing>.99 && bad==0 && absent==0 && astray==0 && worst<2.5;
        if (!random || !good) std::cout<<style.name<<(moving?" (run)":" (idle)")<<": confidence "<<r.confidence<<", worst joint "<<worst<<" cm at "<<at<<", fingers "
                 <<(fingers?finger/fingers:0)<<" cm, wrong "<<bad<<", missing "<<absent<<", astray "<<astray<<", facing "<<facing<<", "<<ms<<" ms, "<<r.bones.size()<<" bones"<<(random?" ["+std::string(style.hidePelvis?"hips hidden ":"")+(style.scattered?"scattered ":"")+(style.shuffled?"shuffled ":"")+"jitter "+std::to_string(style.jitter)+" lively "+std::to_string(style.liveliness)+"]":"")<<"\n";
        worstMain=std::max(worstMain,worst);
        wrong+=bad;missing+=absent;
        if (!random) CHECK(good);
        else if (facing<.99) CHECK(!"faces the wrong way");
        const auto folder=std::filesystem::absolute("rig-case");
        r.mesh=rig::fingerprint(c.mesh);
        rig::Rig back;
        CHECK(rig::save(folder,r) && rig::load(folder,r.mesh,back) && back.bones.size()==r.bones.size() && !rig::load(folder,r.mesh+1,back));
        return good;
    };
    if (argc<=2) for (const auto &s:styles()) {run(s,false,true);run(s,true,true);}
    if (argc>2) {
        // One random character on its own, with what the solver saw: rig 0 <seed>
        const unsigned seed=unsigned(std::atoi(argv[2]));
        reported=true;
        run(random_style(seed),seed%3==2,true);
        return 0;
    }
    // Animals and things are refused, whoever they remind of.
    for (int kind=1;kind<=3;++kind) for (unsigned seed=1;seed<=3;++seed) {
        const Character c(kind,seed);
        std::vector<rig::Shape> shapes;
        for (const auto &r:c.ranges) shapes.push_back(rig::measure(c.mesh,r));
        rig::Observer o(shapes);
        for (int i=0;i<40;++i) {
            const auto tables=c.fill(c.pose(c.idle(float(i)*.13f)));
            std::vector<const float *> list;
            for (const auto &q:tables) list.push_back(q[0].m);
            o.add(list);
        }
        std::string why="taken for a person";
        try {o.solve();CHECK(!"an animal dances");} catch (const std::exception &e) {why=e.what();}
        if (seed==1) std::cout<<c.style.name<<": "<<why<<"\n";
    }
    const int many=argc>1?std::max(1,std::atoi(argv[1])):60;
    int good{},total{};
    for (int i=0;i<many;++i) {good+=run(random_style(unsigned(i)),i%3==2,true);++total;}
    std::cout<<"random characters: "<<good<<" of "<<total<<" without a flaw, "<<refused<<" refused\n";
    std::cout<<"joints "<<mains<<", mean error "<<sumMain/mains<<" cm, worst "<<worstMain<<" cm, fingers mean "<<sumFinger/fingerCount<<" cm, wrong names "<<wrong<<" of "<<named<<", missing "<<missing<<"\n";
    if (failed) return 1;
    std::cout<<"rig checks passed\n";
}
