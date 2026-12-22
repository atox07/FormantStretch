#include "StretchVoice.h"
#include <cstdio>
#include <vector>
#include <cmath>
#include <memory>
#include <numbers>

static std::shared_ptr<WaveData> tone() {
    auto w = std::make_shared<WaveData>();
    w->sampleRate = 44100;
    for (int i = 0; i < 44100; ++i) {
        const double t = i / 44100.0;
        float v = 0;
        for (int h = 1; h <= 8; ++h) v += float(.2 / h * std::sin(2 * std::numbers::pi * 220 * h * t));
        w->stereo.push_back(v); w->stereo.push_back(v);
    }
    w->prepareSlide();
    return w;
}

int main() {
    auto w = tone();
    StretchVoice v(w, 0, w->frames(), 44100, 220, .3, .7, 4., true);
    std::vector<float> out, l(64), r(64);
    auto run = [&](int samples) {
        for (int done = 0; done < samples; done += 64) {
            const int n = v.render(l.data(), r.data(), 64);
            out.insert(out.end(), l.begin(), l.begin() + n);
            if (n < 64) return false;
        }
        return true;
    };
    bool ok = run(44100 * 8);                 // held 8 s on a 1 s sample
    // head is bit-exact (before the zone)
    for (int i = 0; i < 8000; ++i) ok &= out[i + 1024] == w->stereo[2 * i];
    const auto rms = [&](int a, int n) { double s = 0; for (int i = a; i < a + n; ++i) s += double(out[i]) * out[i]; return std::sqrt(s / n); };
    const double reference = rms(2000, 4410);
    double lo = 9, hi = 0, jump = 0, cycles = 0;
    for (int a = 22050; a + 4410 < 44100 * 8; a += 4410) { lo = std::min(lo, rms(a, 4410) / reference); hi = std::max(hi, rms(a, 4410) / reference); }
    for (int i = 22050; i < 44100 * 8; ++i) {
        jump = std::max(jump, double(std::abs(out[i] - out[i - 1])));
        if (out[i - 1] < 0 && out[i] >= 0) ++cycles;
    }
    double sourceJump = 0;
    for (int i = 1; i < w->frames(); ++i) sourceJump = std::max(sourceJump, double(std::abs(w->stereo[2 * i] - w->stereo[2 * i - 2])));
    const double hz = cycles / ((44100 * 8 - 22050) / 44100.0);
    v.release();
    const size_t before = out.size();
    ok &= !run(44100 * 2);                    // the voice must end by itself
    const double tail = double(out.size() - before) / 44100;
    std::printf("level %.3f..%.3f  pitch %.2f Hz  max step %.4f (source %.4f)  tail %.3f s\n", lo, hi, hz, jump, sourceJump, tail);
    ok &= lo > .85 && hi < 1.15 && std::abs(hz - 220) < 1.5 && jump < sourceJump * 1.3 && tail > .25 && tail < .45;
    // Known length: one pass, and the ending closes exactly on the note end.
    for (int seconds : {2, 6}) {
        StretchVoice n(w, 0, w->frames(), 44100, 220, .3, .7, 4., true, 44100. * seconds);
        int total = 0, got = 64;
        while (got == 64 && total < 44100 * 20) { got = n.render(l.data(), r.data(), 64); total += got; }
        const double length = double(total - StretchVoice::latencySamples) / 44100;
        std::printf("note %d s -> sound %.3f s\n", seconds, length);
        ok &= std::abs(length - seconds) < .05;
    }
    std::puts(ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
