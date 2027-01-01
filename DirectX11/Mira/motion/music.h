// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// The soundtrack of a performance, decoded by Windows and mixed into the
// default output next to the game. Nothing is loaded before the first use.
namespace mira::motion {
// Decodes any format Media Foundation reads into 48 kHz stereo. One thread.
class Decoder {
    struct State;
    std::unique_ptr<State> state;
public:
    static constexpr uint32_t rate=48000,channels=2;
    // Throws std::runtime_error when the file cannot be decoded.
    explicit Decoder(const std::filesystem::path &path);
    ~Decoder();
    Decoder(const Decoder &)=delete;
    Decoder &operator=(const Decoder &)=delete;
    double seconds() const; // 0 when unknown
    void seek(double seconds);
    // The next samples, interleaved, and the time of the first. False at
    // the end. A block can start before a time just sought.
    bool read(std::vector<float> &samples,double &at);
};

// Plays one file on a thread of its own. Every call returns at once.
class Music {
    struct State;
    std::unique_ptr<State> state;
public:
    Music();
    ~Music();
    Music(const Music &)=delete;
    Music &operator=(const Music &)=delete;
    void play(const std::filesystem::path &path,double from=0,float volume=1);
    void seek(double seconds);
    void pause(bool paused);
    void volume(float value);
    void stop();
    struct Report {
        bool running{};   // position() follows the output device
        bool finished{};
        double position{},length{};
        std::string error;
    };
    // What the listener hears now, latency included.
    Report report() const;
};
}
