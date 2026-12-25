// audio_loopback.cpp — C++20, Windows 10/11 x64. Resilient WASAPI capture, mono/float conversion, auto-failover.
#include "audio_loopback.hpp"

#include <audioclientactivationparams.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace snapback {
namespace {

WAVEFORMATEX makePcm48k(uint16_t channels) {
    WAVEFORMATEX w{};
    w.wFormatTag = WAVE_FORMAT_PCM; w.nChannels = channels; w.nSamplesPerSec = 48000;
    w.wBitsPerSample = 16; w.nBlockAlign = static_cast<WORD>(channels * 2);
    w.nAvgBytesPerSec = 48000u * w.nBlockAlign;
    return w;
}

class ActivateHandler : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    explicit ActivateHandler(HANDLE ev) : ev_(ev) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IActivateAudioInterfaceCompletionHandler) || riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG r = --refs_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override { op_ = op; SetEvent(ev_); return S_OK; }
    Microsoft::WRL::ComPtr<IActivateAudioInterfaceAsyncOperation> op_;
private:
    std::atomic<ULONG> refs_{1}; HANDLE ev_;
};

bool isFloatFormat(const WAVEFORMATEX* wfx) {
    if (!wfx) return false;
    if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
        return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
    }
    return false;
}

float computePeakNorm(const std::vector<int16_t>& pcm) {
    int mx = 0;
    for (int16_t s : pcm) {
        const int a = (s < 0) ? -static_cast<int>(s) : static_cast<int>(s);
        if (a > mx) mx = a;
    }
    return std::clamp(static_cast<float>(mx) / 28000.0f, 0.0f, 1.0f);
}

} // namespace

bool AudioCapturer::initProcessLoopback(uint32_t pid) {
    if (pid == 0) return false;
    const WAVEFORMATEX wfx = makePcm48k(2);
    AUDIOCLIENT_ACTIVATION_PARAMS p{};
    p.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    p.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    p.ProcessLoopbackParams.TargetProcessId = pid;
    PROPVARIANT pv{}; pv.vt = VT_BLOB; pv.blob.cbSize = sizeof(p); pv.blob.pBlobData = reinterpret_cast<BYTE*>(&p);
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    auto* h = new ActivateHandler(ev);
    Microsoft::WRL::ComPtr<IActivateAudioInterfaceAsyncOperation> asyncOp;
    const HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &pv, h, &asyncOp);
    bool ok = false;
    if (SUCCEEDED(hr) && WaitForSingleObject(ev, 1000) == WAIT_OBJECT_0 && h->op_) {
        HRESULT hrAct = E_FAIL; Microsoft::WRL::ComPtr<IUnknown> unk;
        if (SUCCEEDED(h->op_->GetActivateResult(&hrAct, &unk)) && SUCCEEDED(hrAct) && unk && SUCCEEDED(unk.As(&gameCli_))) {
            const DWORD fl = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            if (SUCCEEDED(gameCli_->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 10000000, 0, &wfx, nullptr)) &&
                SUCCEEDED(gameCli_->GetService(IID_PPV_ARGS(&gameCap_))) && SUCCEEDED(gameCli_->Start())) {
                gameFmt_ = {48000, 2, 16, false};
                ok = true;
            }
        }
    }
    h->Release(); CloseHandle(ev);
    if (!ok) { gameCap_.Reset(); gameCli_.Reset(); }
    return ok;
}

bool AudioCapturer::initEndpoint(int dataFlow, DWORD flags, const std::wstring& devId,
                                 Microsoft::WRL::ComPtr<IAudioClient>& cli, Microsoft::WRL::ComPtr<IAudioCaptureClient>& cap,
                                 StreamFmt& outFmt) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;

    auto tryDevice = [&](IMMDevice* dev) -> bool {
        if (!dev) return false;
        DWORD state = 0;
        if (FAILED(dev->GetState(&state)) || state != DEVICE_STATE_ACTIVE) return false;
        const DWORD autoFl = flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

        // 1) Try 48kHz Stereo 16-bit via WASAPI AUTOCONVERTPCM
        // 2) Fallback to 48kHz Mono 16-bit (some USB/Bluetooth mics reject stereo AUTOCONVERTPCM)
        for (uint16_t ch : {uint16_t{2}, uint16_t{1}}) {
            cli.Reset(); cap.Reset();
            if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(cli.ReleaseAndGetAddressOf())))) return false;
            const WAVEFORMATEX wfx = makePcm48k(ch);
            if (SUCCEEDED(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, autoFl, 10000000, 0, &wfx, nullptr)) &&
                SUCCEEDED(cli->GetService(IID_PPV_ARGS(&cap))) && SUCCEEDED(cli->Start())) {
                outFmt = {48000, ch, 16, false};
                return true;
            }
        }

        // 3) Final fallback: open directly in device's native mix format and convert in software
        cli.Reset(); cap.Reset();
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(cli.ReleaseAndGetAddressOf())))) return false;
        WAVEFORMATEX* mix = nullptr;
        if (SUCCEEDED(cli->GetMixFormat(&mix)) && mix) {
            const bool ok = SUCCEEDED(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 10000000, 0, mix, nullptr)) &&
                            SUCCEEDED(cli->GetService(IID_PPV_ARGS(&cap))) && SUCCEEDED(cli->Start());
            if (ok) outFmt = {mix->nSamplesPerSec, mix->nChannels, mix->wBitsPerSample, isFloatFormat(mix)};
            CoTaskMemFree(mix);
            if (ok) return true;
        }
        cap.Reset(); cli.Reset();
        return false;
    };

    if (!devId.empty()) {
        Microsoft::WRL::ComPtr<IMMDevice> specific;
        if (SUCCEEDED(en->GetDevice(devId.c_str(), &specific)) && tryDevice(specific.Get())) return true;
    }
    // Default fallback: prefer eConsole first (matches Windows default sound & Voicemod/headset), then eCommunications
    for (ERole role : {eConsole, eCommunications}) {
        Microsoft::WRL::ComPtr<IMMDevice> defDev;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(static_cast<EDataFlow>(dataFlow), role, &defDev)) && tryDevice(defDev.Get())) return true;
    }
    return false;
}

bool AudioCapturer::start(uint32_t targetPid, bool gameAudio, bool processOnly, bool captureMic, const std::wstring& micId) {
    stop();
    wantGame_ = gameAudio; wantMic_ = captureMic; savedMicId_ = micId;
    procSilentTicks_ = 0; procSawSound_ = false;
    if (gameAudio) {
        if (processOnly && initProcessLoopback(targetPid)) procLoopback_ = true;
        else initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
    }
    if (captureMic) initEndpoint(eCapture, 0, micId, micCli_, micCap_, micFmt_);
    return gameCap_ != nullptr || micCap_ != nullptr;
}

bool AudioCapturer::readClientFrames(IAudioCaptureClient* cap, const StreamFmt& fmt, std::vector<int16_t>& dst, bool& outInvalidated) {
    dst.clear(); outInvalidated = false;
    if (!cap) return false;
    UINT32 pktFrames = 0;
    for (int guard = 0; guard < 64; ++guard) {
        const HRESULT hrSz = cap->GetNextPacketSize(&pktFrames);
        if (hrSz == AUDCLNT_E_DEVICE_INVALIDATED) { outInvalidated = true; return false; }
        if (FAILED(hrSz) || pktFrames == 0) break;
        BYTE* data = nullptr; UINT32 nFrames = 0; DWORD flags = 0;
        const HRESULT hrBuf = cap->GetBuffer(&data, &nFrames, &flags, nullptr, nullptr);
        if (hrBuf == AUDCLNT_E_DEVICE_INVALIDATED) { outInvalidated = true; return false; }
        if (FAILED(hrBuf)) break;

        const bool silent = ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) || !data;
        const uint32_t outFrames = (fmt.rate == 48000 || fmt.rate == 0)
            ? nFrames : static_cast<uint32_t>((static_cast<uint64_t>(nFrames) * 48000ULL) / fmt.rate);
        const size_t oldSz = dst.size();
        dst.resize(oldSz + static_cast<size_t>(outFrames) * 2, 0);

        if (!silent && outFrames > 0) {
            if (!fmt.isFloat && fmt.bits == 16 && fmt.channels == 2 && fmt.rate == 48000) {
                std::memcpy(dst.data() + oldSz, data, static_cast<size_t>(nFrames) * 4);
            } else {
                const uint16_t ch = std::max<uint16_t>(1, fmt.channels);
                const float ratio = (fmt.rate > 0) ? (static_cast<float>(fmt.rate) / 48000.0f) : 1.0f;
                for (uint32_t i = 0; i < outFrames; ++i) {
                    const uint32_t si = std::min(nFrames - 1, static_cast<uint32_t>(i * ratio));
                    int16_t l = 0, r = 0;
                    if (fmt.isFloat && fmt.bits == 32) {
                        const float* fp = reinterpret_cast<const float*>(data) + static_cast<size_t>(si) * ch;
                        const float fl = std::clamp(fp[0], -1.0f, 1.0f);
                        const float fr = std::clamp(ch >= 2 ? fp[1] : fp[0], -1.0f, 1.0f);
                        l = static_cast<int16_t>(fl * 32767.0f);
                        r = static_cast<int16_t>(fr * 32767.0f);
                    } else if (fmt.bits == 16) {
                        const int16_t* ip = reinterpret_cast<const int16_t*>(data) + static_cast<size_t>(si) * ch;
                        l = ip[0]; r = (ch >= 2) ? ip[1] : ip[0];
                    }
                    dst[oldSz + static_cast<size_t>(i) * 2] = l;
                    dst[oldSz + static_cast<size_t>(i) * 2 + 1] = r;
                }
            }
        }
        cap->ReleaseBuffer(nFrames);
    }
    return !dst.empty();
}

void AudioCapturer::drainPcm(std::vector<int16_t>& outMain, std::vector<int16_t>& outMic, bool separate, float gameVol, float micVol) {
    outMain.clear(); outMic.clear();
    bool gameInv = false, micInv = false;
    readClientFrames(gameCap_.Get(), gameFmt_, gameTmp_, gameInv);
    readClientFrames(micCap_.Get(), micFmt_, micTmp_, micInv);

    // Auto-failover: if Process Loopback yields zero sound for ~2.5s (EAC/Chrome/7.1 headset) or device invalidated -> System Loopback
    if (gameInv && wantGame_) {
        if (gameCli_) gameCli_->Stop();
        gameCap_.Reset(); gameCli_.Reset(); procLoopback_ = false;
        initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
    } else if (procLoopback_ && wantGame_ && !procSawSound_) {
        const float gp = computePeakNorm(gameTmp_);
        if (gp > 0.002f) { procSawSound_ = true; procSilentTicks_ = 0; }
        else if (++procSilentTicks_ >= 150) {
            if (gameCli_) gameCli_->Stop();
            gameCap_.Reset(); gameCli_.Reset(); procLoopback_ = false; procSilentTicks_ = 0;
            initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
        }
    }
    if (micInv && wantMic_) {
        if (micCli_) micCli_->Stop();
        micCap_.Reset(); micCli_.Reset();
        initEndpoint(eCapture, 0, savedMicId_, micCli_, micCap_, micFmt_);
    }

    const float rawGp = computePeakNorm(gameTmp_) * std::min(gameVol, 1.5f);
    const float rawMp = computePeakNorm(micTmp_) * std::min(micVol, 1.5f);
    gamePeak_ = std::max(std::min(1.0f, rawGp), gamePeak_ * 0.84f);
    micPeak_ = std::max(std::min(1.0f, rawMp), micPeak_ * 0.84f);
    if (gamePeak_ < 0.005f) gamePeak_ = 0.0f;
    if (micPeak_ < 0.005f) micPeak_ = 0.0f;

    gameAcc_.insert(gameAcc_.end(), gameTmp_.begin(), gameTmp_.end());
    micAcc_.insert(micAcc_.end(), micTmp_.begin(), micTmp_.end());
    if (gameCap_ && micCap_) {
        if (micAcc_.size() > gameAcc_.size() + 2880) gameAcc_.resize(micAcc_.size() - 960, 0);
        else if (gameAcc_.size() > micAcc_.size() + 2880) micAcc_.resize(gameAcc_.size() - 960, 0);
    }
    auto scaleCopy = [](const std::vector<int16_t>& s, float vol, std::vector<int16_t>& d) {
        d.resize(s.size());
        for (size_t i = 0; i < s.size(); ++i) d[i] = static_cast<int16_t>(std::clamp(static_cast<int>(s[i] * vol), -32768, 32767));
    };
    if (separate && gameCap_ && micCap_) {
        scaleCopy(gameAcc_, gameVol, outMain); gameAcc_.clear();
        scaleCopy(micAcc_, micVol, outMic); micAcc_.clear(); return;
    }
    if (!gameCap_) { scaleCopy(micAcc_, micVol, outMain); micAcc_.clear(); return; }
    if (!micCap_)  { scaleCopy(gameAcc_, gameVol, outMain); gameAcc_.clear(); return; }
    const size_t n = std::min(gameAcc_.size(), micAcc_.size());
    if (n == 0) return;
    outMain.resize(n);
    for (size_t i = 0; i < n; ++i) outMain[i] = static_cast<int16_t>(std::clamp(static_cast<int>(gameAcc_[i] * gameVol + micAcc_[i] * micVol), -32768, 32767));
    gameAcc_.erase(gameAcc_.begin(), gameAcc_.begin() + static_cast<ptrdiff_t>(n));
    micAcc_.erase(micAcc_.begin(), micAcc_.begin() + static_cast<ptrdiff_t>(n));
}

void AudioCapturer::stop() {
    if (gameCli_) gameCli_->Stop(); if (micCli_) micCli_->Stop();
    gameCap_.Reset(); gameCli_.Reset(); micCap_.Reset(); micCli_.Reset();
    gameAcc_.clear(); micAcc_.clear();
    procLoopback_ = procSawSound_ = wantGame_ = wantMic_ = false;
    procSilentTicks_ = 0; gamePeak_ = micPeak_ = 0.0f;
}

} // namespace snapback
