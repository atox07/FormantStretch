#pragma once
#include "WaveLoader.h"
#include "VocalSpectrum.h"
#include <cstdint>
#include <memory>

// Same DSP as SlideVoice (read/resample/align/makeGrain/mix); only the source timeline differs.
class StretchVoice {
public:
    static constexpr int latencySamples = 1024;
    // zoneFrom/zoneTo are fractions (0..1) of the slice.
    StretchVoice(std::shared_ptr<const WaveData>, int first, int last, double rate, double nominalHz,
                 double zoneFrom, double zoneTo, double stretch, bool playTail,
                 double noteSamples = 0.); // 0 = length unknown (live playing)
    int render(float* left, float* right, int count);
    void setPlaybackScale(double value) { playbackTarget = std::clamp(value, 1./64., 64.); }
    void setStretch(double value) { stretch_ = std::clamp(value, 1., 64.); }
    void release();

private:
    using Stereo = std::array<float,2>;
    static constexpr int fftSize = 1024, maxHop = 384;
    struct Frame {
        double position = 0., samplerStep = 1., wetStep = 1.;
        Stereo dry{};
        float mix = 0., gain = 1.;
        bool stretched = false;
    };
    std::shared_ptr<const WaveData> wav;
    int begin, end, hop, fadeSamples, mixStep = 0;
    double position, step, playbackFollow, nominalPeriod;
    double playback = 1., playbackTarget = 1.;
    double zoneStart = 0., zoneEnd = 0., stretch_ = 4., noteLength = 0.;
    bool playTail = true, releasing = false, engaged = false;
    int64_t clock = 0, sourceEnd = -1, releaseAt = -1;
    std::array<Frame,2*latencySamples> ring{};
    Frame& frame(int64_t t) { return ring[size_t(t) % ring.size()]; }
    Stereo read(double where) const noexcept;
    Stereo resample(double where, double speed) const;
    double align(double nominal, double previous, double speed, double period) const;
    void makeGrain(int64_t t);
    Stereo wet(int64_t t);
    Stereo mix(const Stereo& dry, const Stereo& wet, float amount);
    double dryPower = 0., wetPower = 0., crossPower = 0.;
    int grainOffset = -1;
    double nextAnchor = 0.;
    std::array<Stereo,2*maxHop> grain{};
    std::array<Stereo,maxHop> overlap{};
    std::array<float,maxHop> fade{};
    std::array<float,fftSize> guard{};
    std::array<std::complex<float>,fftSize> spectrum{};
};
