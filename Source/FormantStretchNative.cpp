#include "FormantStretchNative.h"
#include "WinEditor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <cwchar>
#include <filesystem>
#include <exception>
#include <atomic>
#include <mutex>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>
#include <thread>

namespace {

char kName[] = "FormantStretch";
char kShort[] = "FormantStretch";
TFruityPlugInfo kInfo = {CurrentSDKVersion, kName, kShort,
                          FPF_Type_FullGen, 0, 0, 0};
struct SavedState {
    uint32_t magic = 0x46535431; // FST1
    uint32_t equal = 0, slices = 12, root = 60, tail = 1;
    int32_t pitchCents = 0;
    float stretch = 4.f, zoneFrom = .4f, zoneTo = .8f;
    wchar_t wav[512]{};
    uint32_t markers = 0; // followed by `markers` SavedSlice records
};
struct SavedSlice { int32_t begin, end; float from, to; };
float decodeFloat(intptr_t value) {
    const uint32_t bits = static_cast<uint32_t>(value);
    float result = 0;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}
int voiceNote(double cents) {
    return 60 + int(std::lround(std::clamp(cents, -6000.0, 6700.0) / 100.0));
}
}

extern "C" __declspec(dllexport) TFruityPlug* _stdcall
CreatePlugInstance(TFruityPlugHost* host, TPluginTag tag) {
    return new FormantStretchNative(tag, host);
}

FormantStretchNative::FormantStretchNative(intptr_t tag, TFruityPlugHost* host)
    : TCPPFruityPlug(tag, host, nullptr) {
    Info = &kInfo;
    PlugHost->Dispatcher(HostTag, FHD_SetLatency, 0, StretchVoice::latencySamples);
}
FormantStretchNative::~FormantStretchNative() {}

void _stdcall FormantStretchNative::DestroyObject() {
    if (editor_) { editor_->close(); delete editor_; editor_ = nullptr; }
    EditorHandle = nullptr;
    TCPPFruityPlug::DestroyObject();
}

intptr_t _stdcall FormantStretchNative::Dispatcher(intptr_t id, intptr_t index, intptr_t value) {
    if (id == FPD_ShowEditor) {
        // The native host checks EditorHandle after this callback. Only publish
        // a real, valid HWND; never leave a stale handle after editor teardown.
        if (!value) {
            if (editor_) editor_->hide();
            EditorHandle = nullptr;
            return 0;
        }
        const auto parent = reinterpret_cast<HWND>(value);
        if (!IsWindow(parent)) {
            EditorHandle = nullptr;
            return 0;
        }
        if (!editor_) editor_ = new NativeEditor(*this);
        EditorHandle = editor_->show(parent);
        if (!IsWindow(EditorHandle)) EditorHandle = nullptr;
        return 0;
    }
    if (id == FPD_SetSampleRate && value >= 8000 && value <= 384000) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            sampleRate_ = double(value);
            AudioRenderer.setSmpRate(int(value));
            stopVoices();
        }
        PlugHost->Dispatcher(HostTag, FHD_SetLatency, 0, StretchVoice::latencySamples);
        return 0;
    }
    if (id == FPD_SetSamplesPerTick) {
        const float v = decodeFloat(value);
        if (std::isfinite(v) && v > 0.01f && v < 500000.f) samplesPerTick_ = v;
        return 0;
    }
    if (id == FPD_Flush || id == FPD_SongPosChanged) {
        std::lock_guard<std::mutex> lock(mutex_);
        stopVoices();
        return 0;
    }
    if (id == FPD_LoadFile && value) {
        const char* path = reinterpret_cast<const char*>(value);
        if (path) {
            // ANSI path is supplied by legacy SDK callback.
            const int n = MultiByteToWideChar(CP_ACP, 0, path, -1, nullptr, 0);
            if (n > 0) {
                std::wstring wide(size_t(n), wchar_t(0));
                MultiByteToWideChar(CP_ACP, 0, path, -1, wide.data(), n);
                wide.resize(size_t(n - 1));
                if (std::filesystem::path(wide).extension() == L".wav") {
                    std::string error;
                    return loadWav(wide, error) ? 1 : 0;
                }
            }
        }
    }
    return TCPPFruityPlug::Dispatcher(id, index, value);
}

int _stdcall FormantStretchNative::ProcessEvent(int eventId, int eventValue, int flags) {
    if (eventId == FPE_MIDI_Pitch) channelPitchCents_.store(eventValue);
    return TCPPFruityPlug::ProcessEvent(eventId, eventValue, flags);
}

void _stdcall FormantStretchNative::GetName(int, int, int, char* name) {
    if (name) name[0] = '\0';
}

void FormantStretchNative::stopVoices() {
    for (auto& voice : voices_) {
        voice->samplePlaying_ = false;
    }
}

void FormantStretchNative::startVoice(Voice& voice, float pitchCents, double noteSamples) {
    const int count = int(slices_.size());
    if (!count || !wav_->frames()) return;
    const int index = std::clamp(voice.note - settings_.firstNote, 0, count - 1);
    voice.baseOffset = 60.0 + pitchCents / 100.0 - (settings_.firstNote + index);
    voice.sliceIndex = lastSlice_ = index;
    lastMidiNote_ = voice.note;
    const auto slice = slices_[size_t(index)];
    const auto zone = zones_[size_t(index)];
    const double sliceHz = 440. * std::exp2((settings_.firstNote + index - 69.) / 12.);
    voice.engine_ = std::make_unique<StretchVoice>(wav_, slice.begin, slice.end, sampleRate_, sliceHz,
        zone.from, zone.to, settings_.stretch, settings_.playTail, noteSamples);
    voice.samplePlaying_ = true;
}

TVoiceHandle _stdcall FormantStretchNative::TriggerVoice(PVoiceParams params, intptr_t tag) {
    if (!params) return FVH_Null;
    const float pitch = params->FinalLevels.Pitch;
    if (!std::isfinite(pitch)) return FVH_Null;
    try {
        auto voice = std::make_unique<Voice>();
        voice->hostTag = tag;
        voice->params = params;
        voice->note = voiceNote(double(pitch) - channelPitchCents_.load());
        // Piano roll notes report their length in ticks; live keys do not.
        const int ticks = PlugHost->Voice_ProcessEvent(tag, FPV_GetLength, 0, 0);
        const double noteSamples = ticks > 0 ? ticks * double(samplesPerTick_.load()) : 0.;
        std::lock_guard<std::mutex> lock(mutex_);
        startVoice(*voice, pitch, noteSamples);
        voices_.push_back(std::move(voice));
        return reinterpret_cast<TVoiceHandle>(voices_.back().get());
    } catch (...) {
        return FVH_Null;
    }
}

void _stdcall FormantStretchNative::Voice_Release(TVoiceHandle handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& v : voices_) {
        if (reinterpret_cast<TVoiceHandle>(v.get()) != handle) continue;
        v->released = true;
        if (v->engine_) v->engine_->release();
        break;
    }
}
void _stdcall FormantStretchNative::Voice_Kill(TVoiceHandle handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = voices_.begin(); it != voices_.end(); ++it) {
        if (reinterpret_cast<TVoiceHandle>(it->get()) != handle) continue;
        voices_.erase(it);
        break;
    }
}

void FormantStretchNative::render(Voice& voice, PWAV32FS buffer, int length) {
    if (!buffer || length <= 0 || !voice.params || !voice.engine_) return;
    const double basePitch = voice.baseOffset + settings_.pitchCents / 100.0;
    voice.engine_->setPlaybackScale(std::exp2(std::clamp(basePitch, -48., 48.) / 12.));
    voice.engine_->setStretch(settings_.stretch);
    const float vol = std::max(0.f, voice.params->FinalLevels.Vol);
    const float pan = std::clamp(voice.params->FinalLevels.Pan, -1.f, 1.f);
    const float leftGain = vol * (pan > 0.f ? 1.f - pan : 1.f);
    const float rightGain = vol * (pan < 0.f ? 1.f + pan : 1.f);
    for (int pos = 0; pos < length && voice.samplePlaying_;) {
        const int run = std::min(64, length - pos);
        const int frames = voice.engine_->render(out_[0].data(), out_[1].data(), run);
        for (int i = 0; i < frames; ++i) {
            buffer[pos + i][0] += out_[0][size_t(i)] * leftGain;
            buffer[pos + i][1] += out_[1][size_t(i)] * rightGain;
        }
        if (frames < run) voice.samplePlaying_ = false;
        pos += run;
    }
}

void _stdcall FormantStretchNative::Gen_Render(PWAV32FS buffer, int& length) {
    if (!buffer || length <= 0) { length = 0; return; }
    // Never wait for a GUI file operation in the audio thread.
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) { length = 0; return; }
    bool rendered = false;
    for (auto& v : voices_) {
        if (v->samplePlaying_) {
            render(*v, buffer, length);
            rendered = true;
        }
    }
    if (!rendered) length = 0;
    // Released handles belong to the host until acknowledged. Host callbacks
    // can re-enter this plugin, so discard the local handle before notifying FL.
    for (;;) {
        const auto done = std::find_if(voices_.begin(), voices_.end(), [](const auto& v) {
            return v->released && !v->samplePlaying_;
        });
        if (done == voices_.end()) break;
        // Keep the old handle's address alive until FL has acknowledged it.
        // A reentrant TriggerVoice must never reuse this address for a new note.
        auto retired = std::move(*done);
        const auto tag = retired->hostTag;
        voices_.erase(done);
        lock.unlock();
        PlugHost->Voice_Kill(tag, FALSE);
        lock.lock();
    }
}

void FormantStretchNative::rebuildSlices() {
    slices_ = sliceWav(*wav_, settings_.equalSlices, settings_.sliceCount);
    zones_.assign(slices_.size(), defaultZone_);
    slicesManuallyEdited_ = false;
    lastMidiNote_ = lastSlice_ = -1;
    stopVoices();
}

bool FormantStretchNative::loadWav(const std::wstring& path, std::string& error) {
    auto wav = std::make_shared<WaveData>();
    if (!readWav(path, *wav, error)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    wav_ = std::move(wav);
    wavPath_ = path;
    rebuildSlices();
    status_ = "WAV loaded";
    return true;
}
void FormantStretchNative::updateSettings(const Settings& input) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto previous = settings_;
    settings_ = input;
    settings_.pitchCents = std::clamp(settings_.pitchCents, -2400, 2400);
    settings_.sliceCount = std::clamp(settings_.sliceCount, 1, 64);
    settings_.firstNote = std::clamp(settings_.firstNote, 0, 127);
    settings_.stretch = std::clamp(settings_.stretch, 1.f, 64.f);
    if (settings_.equalSlices != previous.equalSlices || settings_.sliceCount != previous.sliceCount)
        rebuildSlices();
}
FormantStretchNative::Display FormantStretchNative::display() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Display d;
    d.settings = settings_;
    d.slices = int(slices_.size());
    if (!wavPath_.empty()) d.wavName = std::filesystem::path(wavPath_).filename().wstring();
    d.wavFullPath = wavPath_;
    d.status = status_;
    d.lastMidiNote = lastMidiNote_;
    d.lastSlice = lastSlice_;
    return d;
}

std::vector<FormantStretchNative::Zone> FormantStretchNative::zoneSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return zones_;
}
void FormantStretchNative::setZone(int slice, Zone zone) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (slice < 0 || slice >= int(zones_.size())) return;
    zone.from = std::clamp(zone.from, 0.f, .98f);
    zone.to = std::clamp(zone.to, zone.from + .02f, 1.f);
    zones_[size_t(slice)] = zone; // used from the next note
}
void FormantStretchNative::copyZoneToAll(int slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (slice < 0 || slice >= int(zones_.size())) return;
    defaultZone_ = zones_[size_t(slice)];
    std::fill(zones_.begin(), zones_.end(), defaultZone_);
}

std::vector<AudioSlice> FormantStretchNative::sliceSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return slices_;
}
bool FormantStretchNative::moveSliceBoundary(int boundaryIndex, int frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (boundaryIndex < 1 || boundaryIndex >= int(slices_.size())) return false;
    auto& left = slices_[size_t(boundaryIndex - 1)];
    auto& right = slices_[size_t(boundaryIndex)];
    // Keep a minimum audible region on either side, and never cross markers.
    const int minGap = std::max(2, wav_->sampleRate / 200); // 5 ms
    const int low = left.begin + minGap;
    const int high = right.end - minGap;
    if (low > high) return false;
    const int boundary = std::clamp(frame, low, high);
    left.end = boundary;
    right.begin = boundary;
    slicesManuallyEdited_ = true;
    // Current playback finishes with its original end until the next note.
    return true;
}

std::vector<int> FormantStretchNative::playingSlices() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<int> active;
    for (const auto& voice : voices_)
        if (voice->samplePlaying_)
            active.push_back(voice->sliceIndex);
    return active;
}

int FormantStretchNative::wavFrameCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return wav_->frames();
}

void _stdcall FormantStretchNative::SaveRestoreState(IStream* stream, BOOL save) {
    if (!stream) return;
    SavedState s;
    if (save) {
        std::lock_guard<std::mutex> lock(mutex_);
        s.equal = settings_.equalSlices;
        s.slices = settings_.sliceCount;
        s.root = settings_.firstNote;
        s.tail = settings_.playTail;
        s.pitchCents = settings_.pitchCents;
        s.stretch = settings_.stretch;
        s.zoneFrom = defaultZone_.from;
        s.zoneTo = defaultZone_.to;
        wcsncpy_s(s.wav, wavPath_.c_str(), _TRUNCATE);
        s.markers = uint32_t(slices_.size());
        stream->Write(&s, sizeof(s), nullptr);
        for (size_t i = 0; i < slices_.size(); ++i) {
            const SavedSlice r{slices_[i].begin, slices_[i].end, zones_[i].from, zones_[i].to};
            stream->Write(&r, sizeof(r), nullptr);
        }
        return;
    }
    ULONG got = 0;
    if (FAILED(stream->Read(&s, sizeof(s), &got)) || got != sizeof(s) || s.magic != 0x46535431) return;
    s.wav[511] = L'\0';
    Settings restored;
    restored.equalSlices = s.equal != 0;
    restored.sliceCount = int(s.slices);
    restored.firstNote = int(s.root);
    restored.playTail = s.tail != 0;
    restored.pitchCents = s.pitchCents;
    restored.stretch = std::isfinite(s.stretch) ? s.stretch : 4.f;
    updateSettings(restored);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (std::isfinite(s.zoneFrom) && std::isfinite(s.zoneTo)) defaultZone_ = {s.zoneFrom, s.zoneTo};
    }
    std::string error;
    if (!s.wav[0] || !loadWav(s.wav, error)) return;
    if (s.markers < 1 || s.markers > uint32_t(wavFrameCount() / 2)) return;
    std::vector<AudioSlice> slices;
    std::vector<Zone> zones;
    for (uint32_t i = 0; i < s.markers; ++i) {
        SavedSlice r{};
        if (FAILED(stream->Read(&r, sizeof(r), &got)) || got != sizeof(r)) return;
        if (r.begin < 0 || r.end <= r.begin || r.end > wavFrameCount() ||
            (i && slices.back().end > r.begin) || !std::isfinite(r.from) || !std::isfinite(r.to)) return;
        slices.push_back({r.begin, r.end});
        zones.push_back({r.from, r.to});
    }
    std::lock_guard<std::mutex> lock(mutex_);
    slices_ = std::move(slices);
    zones_ = std::move(zones);
    slicesManuallyEdited_ = true;
}
