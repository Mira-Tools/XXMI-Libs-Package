#pragma once
#include <filesystem>
#include <memory>
#include <string>

// What the stage needs of a music player, and all it knows of one. soundtrack.cpp plays through Mira/AudioMusic.h;
// another one only has to replace that file.
namespace mira::stage {
class Soundtrack {
public:
    virtual ~Soundtrack()=default;
    // Every call comes from the drawing thread and returns at once. Times are seconds into the file.
    virtual void play(const std::filesystem::path &file,double from,float volume)=0;
    virtual void pause(bool paused)=0; // keeps the place
    virtual void seek(double to)=0;    // also after the end, which plays it again
    virtual void stop()=0;
    virtual void volume(float value)=0;
    virtual void speed(float) {}       // 1 as recorded, for this file and the next ones
    // A folder for what it has to remember, before anything else.
    virtual void home(const std::filesystem::path &) {}
    // How much of the game's own sound is left from now on, 1 for all of it. Every frame of a performance.
    virtual void duck(float) {}
    virtual void release() {}          // the performance is over, and the game is as loud as before
    virtual std::string complaint() {return {};} // for the log, once
    struct Now {
        bool heard{};       // `time` is what the listener hears now, with the delay of the device
        bool over{};        // played to its end
        double time{};
        std::string error;  // why it does not play
    };
    virtual Now now()=0;
};
std::unique_ptr<Soundtrack> make_soundtrack();
}
