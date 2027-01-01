// From tests/motion_library.cpp of Mira-Tools/EFMR b2e838d (MIT).
// with: Mira/motion/library.cpp
#include "../../DirectX11/Mira/motion/library.h"
#include "../../DirectX11/Mira/motion/clock.h"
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
        "face2=c.vmd\r\nmusic=song.mp3\r\naudio_offset=-0.25\r\nunknown=1\r\n");
    touch("Guess/Camera_x.vmd");touch("Guess/Main.vmd");touch("Guess/Lip.vmd");touch("Guess/t.flac");touch("Guess/readme.txt");
    touch("Escape/set.ini","[set]\nmotion=../10 Last/dance.vmd\n");
    touch("Missing/set.ini","[set]\nmotion=none.vmd\n");
    touch("Gap/a.vmd");touch("Gap/set.ini","[set]\nmotion3=a.vmd\n");
    touch("Empty/readme.txt");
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
    CHECK(read_library(root/"none",problems).empty());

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
    std::cout<<"motion library checks passed\n";
}
