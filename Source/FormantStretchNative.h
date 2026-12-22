#pragma once
#include "fp_cplug.h"
#include "WaveLoader.h"
#include "StretchVoice.h"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class NativeEditor;

class FormantStretchNative final : public TCPPFruityPlug {
public:
    struct Zone { float from = .40f, to = .80f; };
    struct Settings {
        bool equalSlices = false;
        int sliceCount = 12;
        int firstNote = 60; // MIDI key assigned to slice 1
        int pitchCents = 0;
        float stretch = 4.f; // how much slower the zone is read
        bool playTail = true;
    };
    struct Display {
        Settings settings;
        int slices = 0;
        std::wstring wavName, wavFullPath;
        std::string status;
        int lastMidiNote = -1, lastSlice = -1;
    };

    FormantStretchNative(intptr_t tag, TFruityPlugHost* host);
    ~FormantStretchNative() override;
    void _stdcall DestroyObject() override;
    intptr_t _stdcall Dispatcher(intptr_t id, intptr_t index, intptr_t value) override;
    int _stdcall ProcessEvent(int eventId, int eventValue, int flags) override;
    void _stdcall SaveRestoreState(IStream* stream, BOOL save) override;
    void _stdcall GetName(int section, int index, int value, char* name) override;
    void _stdcall Gen_Render(PWAV32FS buffer, int& length) override;
    TVoiceHandle _stdcall TriggerVoice(PVoiceParams params, intptr_t tag) override;
    void _stdcall Voice_Release(TVoiceHandle handle) override;
    void _stdcall Voice_Kill(TVoiceHandle handle) override;

    bool loadWav(const std::wstring& path, std::string& error);
    void updateSettings(const Settings& value);
    Display display() const;
    std::vector<AudioSlice> sliceSnapshot() const;
    std::vector<int> playingSlices() const;
    int wavFrameCount() const;
    bool moveSliceBoundary(int boundaryIndex, int frame);
    std::vector<Zone> zoneSnapshot() const;
    void setZone(int slice, Zone zone);
    void copyZoneToAll(int slice);

private:
    struct Voice {
        intptr_t hostTag = 0;
        PVoiceParams params = nullptr;
        int note = 60;
        double baseOffset = 0;
        bool released = false;
        int sliceIndex = -1;
        bool samplePlaying_ = false;
        std::unique_ptr<StretchVoice> engine_;
    };
    mutable std::mutex mutex_;
    Settings settings_;
    std::shared_ptr<const WaveData> wav_ = std::make_shared<WaveData>();
    std::vector<AudioSlice> slices_;
    std::vector<Zone> zones_; // one per slice
    Zone defaultZone_;
    bool slicesManuallyEdited_ = false;
    int lastMidiNote_ = -1, lastSlice_ = -1;
    std::wstring wavPath_;
    std::string status_ = "Load a chromatic WAV to begin";
    std::vector<std::unique_ptr<Voice>> voices_;
    NativeEditor* editor_ = nullptr;

    double sampleRate_ = 44100;
    std::atomic<int> channelPitchCents_{0};
    std::atomic<float> samplesPerTick_{0.f};
    std::array<std::array<float, 64>, 2> out_{};

    void stopVoices();
    void rebuildSlices();
    void startVoice(Voice& voice, float pitchCents, double noteSamples);
    void render(Voice& voice, PWAV32FS buffer, int length);
};
