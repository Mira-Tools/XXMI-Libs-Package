#include "soundtrack.h"
#include "../AudioMusic.h"

namespace mira::stage {
namespace {
// A voice of the mixer that scripts play their sounds with.
class Player final:public Soundtrack {
    Mira::Music music;
public:
    void play(const std::filesystem::path &file,double from,float volume) override {music.play(file,from,volume);}
    void pause(bool paused) override {music.pause(paused);}
    void seek(double to) override {music.seek(to);}
    void stop() override {music.stop();}
    void volume(float value) override {music.volume(value);}
    Now now() override {
        auto r=music.report();
        return {r.running,r.finished,r.position,std::move(r.error)};
    }
};
}
std::unique_ptr<Soundtrack> make_soundtrack() {return std::make_unique<Player>();}
}
