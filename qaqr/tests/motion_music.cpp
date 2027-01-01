// From tests/motion_music.cpp of Mira-Tools/EFMR b2e838d (MIT).
// with: Mira/motion/music.cpp
#include "../../DirectX11/Mira/motion/music.h"
#include <windows.h>
#include <objbase.h>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

#pragma comment(lib,"ole32.lib")
using namespace mira::motion;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

// Decoding only. Nothing here opens an output device or makes a sound.
int main() {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    namespace fs=std::filesystem;
    const auto dir=fs::absolute("music-case");
    fs::create_directories(dir);
    // Two seconds of 44.1 kHz mono whose level tells the time.
    const auto path=dir/L"\u97f3\u4e50.wav";
    {
        std::ofstream out(path,std::ios::binary);
        const uint32_t rate=44100,frames=rate*2,bytes=frames*2;
        const auto put=[&](auto v) {out.write(reinterpret_cast<const char *>(&v),sizeof v);};
        out.write("RIFF",4);put(uint32_t(36+bytes));out.write("WAVEfmt ",8);
        put(uint32_t(16));put(uint16_t(1));put(uint16_t(1));put(rate);put(rate*2);put(uint16_t(2));put(uint16_t(16));
        out.write("data",4);put(bytes);
        for (uint32_t i=0;i<frames;++i) put(int16_t(double(i)/frames*30000));
    }
    Decoder decoder(path);
    CHECK(std::abs(decoder.seconds()-2)<.01);
    std::vector<float> block;
    double at{};
    size_t total{};
    bool right=true;
    const auto level=[](double t) {return t/2*30000/32768;};
    while (decoder.read(block,at)) {
        const auto middle=block.size()/4;
        const double t=at+double(middle)/Decoder::rate;
        if (t>.05 && t<1.95) right=right && std::abs(block[middle*2]-level(t))<.01 && block[middle*2]==block[middle*2+1];
        total+=block.size()/Decoder::channels;
    }
    CHECK(right && std::abs(double(total)-2*Decoder::rate)<Decoder::rate*.02);
    decoder.seek(1.5);
    CHECK(decoder.read(block,at) && at<=1.55 && at>1);
    bool refused{};
    try {Decoder missing(dir/"none.wav");} catch (const std::runtime_error &) {refused=true;}
    CHECK(refused);
    {
        // An idle player owns no thread and stops at once.
        Music music;
        CHECK(!music.report().running);
        music.stop();
    }
    std::cout<<"motion music checks passed\n";
}
