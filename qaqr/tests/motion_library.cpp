// From tests/motion_library.cpp of Mira-Tools/EFMR 605ad8d (MIT).
// with: Mira/motion/library.cpp Mira/motion/retarget.cpp Mira/motion/skeleton.cpp Mira/motion/vmd.cpp
#include "../../DirectX11/Mira/motion/clock.h"
#include "../../DirectX11/Mira/motion/library.h"
#include <fstream>
#include <iostream>
#include <limits>

using namespace mira::motion;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    const auto root=fs::absolute("library-case");
    fs::remove_all(root); // created by this test only
    const auto touch=[&](const fs::path &p,std::string_view text="x") {
        fs::create_directories((root/p).parent_path());
        std::ofstream(root/p,std::ios::binary)<<text;
    };
    touch("10 Last/dance.vmd");
    touch(L"2 \u821e/a.vmd");touch(L"2 \u821e/b.vmd");touch(L"2 \u821e/c.vmd");touch(L"2 \u821e/song.mp3");
    touch(L"2 \u821e/set.ini","\xef\xbb\xbf[set]\r\nname=\xe8\x88\x9e\r\nmotion=a.vmd\r\nmotion2 = b.vmd\r\n; note\r\n"
        "face2=c.vmd\r\nmodel=b.pmx\r\nmusic=song.mp3\r\naudio_offset=-0.25\r\nunknown=1\r\n");
    touch("Guess/Camera_x.vmd");touch("Guess/Main.vmd");touch("Guess/Lip.vmd");touch("Guess/t.flac");touch("Guess/readme.txt");
    touch("Escape/set.ini","[set]\nmotion=../10 Last/dance.vmd\n");
    touch("Missing/set.ini","[set]\nmotion=none.vmd\n");
    touch("Gap/a.vmd");touch("Gap/set.ini","[set]\nmotion3=a.vmd\n");
    touch("Empty/readme.txt");
    // One model is taken unasked, one of two only by name.
    touch("Guess/Body.PMX");
    touch("10 Last/a.pmx");touch("10 Last/b.pmx");
    touch(L"2 \u821e/a.pmx");touch(L"2 \u821e/b.pmx");
    touch("DISABLED_Off/a.vmd");
    std::vector<std::string> problems;
    const auto sets=read_library(root,problems);
    CHECK(sets.size()==3 && problems.size()==4);
    CHECK(sets[0].name=="\xe8\x88\x9e" && sets[1].id=="10 Last" && sets[2].id=="Guess");
    const auto &full=sets[0];
    CHECK(full.motions.size()==2 && full.motions[1].filename()=="b.vmd" && full.faces.size()==2 &&
          full.faces[0].empty() && full.faces[1].filename()=="c.vmd" && full.camera.empty());
    CHECK(full.music.filename()=="song.mp3" && full.audioOffset==-.25);
    const auto &guess=sets[2];
    CHECK(guess.motions.size()==1 && guess.motions[0].filename()=="Main.vmd" && guess.faces.size()==1 &&
          guess.camera.filename()=="Camera_x.vmd" && guess.music.filename()=="t.flac");
    CHECK(full.model.filename()=="b.pmx" && sets[1].model.empty() && guess.model.filename()=="Body.PMX");
    touch("Guess/set.ini","[set]\nmotion=Main.vmd\n");
    Set again;
    std::string problem;
    CHECK(read_set(root/"Guess",again,problem) && again.model.filename()=="Body.PMX");
    touch("Guess/set.ini","[set]\nmotion=Main.vmd\nmodel=\n");
    CHECK(read_set(root/"Guess",again,problem) && again.model.empty());
    touch("Guess/set.ini","[set]\nmotion=Main.vmd\nmodel=other.pmx\n");
    CHECK(!read_set(root/"Guess",again,problem) && !problem.empty());
    CHECK(read_library(root/"none",problems).empty());

    // Hands that hold something, and who dances.
    touch("Pair/a.vmd");touch("Pair/b.vmd");
    Set pair;
    touch("Pair/set.ini","[contact early]\nhand=left\nto=stage\noffset=0.5,1,0\n[Set]\nmotion=a.vmd\nmotion2=b.vmd\n"
        "[contact palms]\ndancer=2\nhand=right\nto= 1 : Bip001_L_Hand\noffset=0, 0.02,-0.03\nturn=0,0,1,0\nfrom=12.5\nuntil=20\nfade_in=0.5\nfade_out=0\nweight=0.5\n"
        "[contact open]\nto=Bip001_Head\n[contact backwards]\nhand=left\nto=Bip001_Head\nfrom=3\nuntil=2\n"
        "[contact typo]\nhand=left\nto=Bip001_Head\nspeed=3\n[contact nobody]\nhand=left\nto=9:Bip001_Head\n[other]\nhand=left\n");
    CHECK(read_set(root/"Pair",pair,problem) && pair.contacts.size()==2 && pair.motions.size()==2);
    CHECK(pair.contacts[0].stage && pair.contacts[0].left && pair.contacts[0].dancer==1 && pair.contacts[0].offset.y==1 && !pair.contacts[0].turns);
    const auto &palms=pair.contacts[1];
    CHECK(palms.dancer==2 && !palms.left && palms.other==1 && palms.bone=="Bip001_L_Hand" && !palms.stage && palms.turns && palms.turn.z==1 &&
          palms.from==12.5 && palms.until==20 && palms.in==.5f && palms.out==0 && palms.weight==.5f && palms.offset.z==-.03f);
    CHECK(pair.note.find("contact open left out")!=pair.note.npos && pair.note.find("backwards")!=pair.note.npos &&
          pair.note.find("typo")!=pair.note.npos && pair.note.find("nobody")!=pair.note.npos && pair.note.find("palms")==pair.note.npos);

    constexpr double silent=std::numeric_limits<double>::quiet_NaN();
    Clock c;
    c.start(10,false);
    for (int i=0;i<60;++i) c.advance(1/60.,silent);
    CHECK(std::abs(c.time-1)<1e-9);
    // Small gaps close gradually, large ones at once.
    for (int i=0;i<90;++i) c.advance(1/60.,c.time+1/60.+.05*std::exp(-i/9.));
    CHECK(c.time>2.5 && c.time<2.6);
    // Behind the clock the music only slows it down.
    const double before=c.time;
    c.advance(.001,before-.2);
    CHECK(c.time==before);
    c.advance(0,5);
    CHECK(c.time==5);
    c.advance(30,silent);
    CHECK(c.time==5.25);
    // The same gap closes as far at 30 and at 240 frames per second.
    double left[2];
    for (const int rate:{30,240}) {
        Clock d;
        d.start(100,false);
        for (int i=1;i<=rate;++i) d.advance(1./rate,double(i)/rate+.2);
        left[rate==240]=1.2-d.time;
    }
    CHECK(left[0]>0 && left[0]<.02 && std::abs(left[0]-left[1])<.01);
    c.seek(9.9);
    CHECK(!c.advance(.2,silent) && c.finished && !c.playing && c.time==10);
    c.start(2,true);
    c.seek(1.9);
    CHECK(c.advance(.2,silent) && std::abs(c.time-.1)<1e-9 && c.playing);
    // At another speed the motion covers another stretch in the same time, and starts over where it should.
    for (const double speed:{.5,2.}) {
        c.start(100,false);
        for (int i=0;i<60;++i) c.advance(1/60.,silent,speed);
        CHECK(std::abs(c.time-speed)<1e-9);
        c.start(2,true);
        int starts=0;
        for (int i=0;i<600;++i) starts+=c.advance(1/60.,silent,speed);
        const double left=10*speed-2*starts;
        CHECK(starts==int(10*speed/2+1e-6) || starts==int(10*speed/2-1e-6));
        CHECK(std::abs(c.time-left)<1e-6 || std::abs(c.time-left-2)<1e-6 || std::abs(c.time-left+2)<1e-6);
    }
    std::cout<<"motion library checks passed\n";
}
