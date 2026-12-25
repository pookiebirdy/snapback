// audio_loopback.cpp — C++20, Windows 10/11 x64. ITU 7.1->stereo folddown, resilient mic failover, 3-track Mix+Stems.
#include "audio_loopback.hpp"

#include <audioclientactivationparams.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propsys.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwctype>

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

float softLimit(float x) {
    if (x > 0.92f) return 0.92f + 0.08f * std::tanh((x - 0.92f) * 4.0f);
    if (x < -0.92f) return -0.92f + 0.08f * std::tanh((x + 0.92f) * 4.0f);
    return x;
}

float computePeakNorm(const std::vector<int16_t>& pcm) {
    int mx = 0;
    for (int16_t s : pcm) {
        const int a = (s < 0) ? -static_cast<int>(s) : static_cast<int>(s);
        if (a > mx) mx = a;
    }
    return std::clamp(static_cast<float>(mx) / 28000.0f, 0.0f, 1.0f);
}

std::wstring deviceFriendlyName(IMMDevice* dev) {
    if (!dev) return {};
    static constexpr PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    Microsoft::WRL::ComPtr<IPropertyStore> ps;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &ps)) || !ps) return {};
    PROPVARIANT pv{}; PropVariantInit(&pv);
    std::wstring out;
    if (SUCCEEDED(ps->GetValue(kFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) out = pv.pwszVal;
    PropVariantClear(&pv);
    return out;
}

bool isVirtualMicName(const std::wstring& name) {
    std::wstring l = name;
    for (wchar_t& c : l) c = static_cast<wchar_t>(std::towlower(c));
    return l.find(L"voicemod") != std::wstring::npos || l.find(L"vb-audio") != std::wstring::npos ||
           l.find(L"cable output") != std::wstring::npos || l.find(L"stereo mix") != std::wstring::npos ||
           l.find(L"virtual") != std::wstring::npos;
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
                                 StreamFmt& outFmt, bool skipVirtualDefault, bool* outIsVirtual) {
    if (outIsVirtual) *outIsVirtual = false;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;

    auto tryNativeMix = [&](IMMDevice* dev) -> bool {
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

    auto tryDevice = [&](IMMDevice* dev) -> bool {
        if (!dev) return false;
        DWORD state = 0;
        if (FAILED(dev->GetState(&state)) || state != DEVICE_STATE_ACTIVE) return false;

        // For 5.1/7.1 surround headsets (nChannels > 2) on render loopback, Windows AUTOCONVERTPCM attenuates by -13.3 dB!
        // Open native mix format instead and perform full-volume ITU-R BS.775 stereo folddown in software.
        if (dataFlow == eRender && (flags & AUDCLNT_STREAMFLAGS_LOOPBACK)) {
            Microsoft::WRL::ComPtr<IAudioClient> probe;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(probe.GetAddressOf()))) && probe) {
                WAVEFORMATEX* mix = nullptr;
                uint16_t nativeCh = 2;
                if (SUCCEEDED(probe->GetMixFormat(&mix)) && mix) { nativeCh = mix->nChannels; CoTaskMemFree(mix); }
                if (nativeCh > 2 && tryNativeMix(dev)) return true;
            }
        }

        const DWORD autoFl = flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        for (uint16_t ch : {uint16_t{2}, uint16_t{1}}) {
            cli.Reset(); cap.Reset();
            if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(cli.ReleaseAndGetAddressOf())))) return false;
            const WAVEFORMATEX wfx = makePcm48k(ch);
            if (SUCCEEDED(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, autoFl, 10000000, 0, &wfx, nullptr)) &&
                SUCCEEDED(cli->GetService(IID_PPV_ARGS(&cap))) && SUCCEEDED(cli->Start())) {
                outFmt = {48000, ch, 16, false};
                if (outIsVirtual) *outIsVirtual = isVirtualMicName(deviceFriendlyName(dev));
                return true;
            }
        }
        if (tryNativeMix(dev)) {
            if (outIsVirtual) *outIsVirtual = isVirtualMicName(deviceFriendlyName(dev));
            return true;
        }
        return false;
    };

    if (!devId.empty() && !skipVirtualDefault) {
        Microsoft::WRL::ComPtr<IMMDevice> specific;
        if (SUCCEEDED(en->GetDevice(devId.c_str(), &specific)) && tryDevice(specific.Get())) return true;
    }

    if (skipVirtualDefault && dataFlow == eCapture) {
        Microsoft::WRL::ComPtr<IMMDeviceCollection> col;
        if (SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col)) && col) {
            UINT cnt = 0; col->GetCount(&cnt);
            for (UINT i = 0; i < cnt && i < 16; ++i) {
                Microsoft::WRL::ComPtr<IMMDevice> cand;
                if (SUCCEEDED(col->Item(i, &cand)) && cand && !isVirtualMicName(deviceFriendlyName(cand.Get()))) {
                    if (tryDevice(cand.Get())) return true;
                }
            }
        }
    }

    for (ERole role : {eConsole, eCommunications}) {
        Microsoft::WRL::ComPtr<IMMDevice> defDev;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(static_cast<EDataFlow>(dataFlow), role, &defDev)) && tryDevice(defDev.Get())) return true;
    }
    return false;
}

bool AudioCapturer::start(uint32_t targetPid, bool gameAudio, bool processOnly, bool captureMic, const std::wstring& micId) {
    stop();
    wantGame_ = gameAudio; wantMic_ = captureMic; savedMicId_ = micId;
    procSilentTicks_ = micSilentTicks_ = 0;
    procSawSound_ = micSawSound_ = triedMicFallback_ = false;
    if (gameAudio) {
        if (processOnly && initProcessLoopback(targetPid)) procLoopback_ = true;
        else initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
    }
    if (captureMic) initEndpoint(eCapture, 0, micId, micCli_, micCap_, micFmt_, false, &micIsVirtual_);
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
                    float fl = 0.f, fr = 0.f;
                    if (fmt.isFloat && fmt.bits == 32) {
                        const float* fp = reinterpret_cast<const float*>(data) + static_cast<size_t>(si) * ch;
                        if (ch >= 8) {
                            // Full-volume ITU-R BS.775 7.1 -> Stereo folddown (eliminates -13.3 dB WASAPI attenuation)
                            fl = fp[0] + 0.7071f * fp[2] + 0.50f * fp[3] + 0.7071f * fp[4] + 0.7071f * fp[6];
                            fr = fp[1] + 0.7071f * fp[2] + 0.50f * fp[3] + 0.7071f * fp[5] + 0.7071f * fp[7];
                        } else if (ch >= 6) {
                            fl = fp[0] + 0.7071f * fp[2] + 0.50f * fp[3] + 0.7071f * fp[4];
                            fr = fp[1] + 0.7071f * fp[2] + 0.50f * fp[3] + 0.7071f * fp[5];
                        } else {
                            fl = fp[0]; fr = (ch >= 2) ? fp[1] : fp[0];
                        }
                    } else if (fmt.bits == 16) {
                        const int16_t* ip = reinterpret_cast<const int16_t*>(data) + static_cast<size_t>(si) * ch;
                        fl = ip[0] / 32768.0f; fr = ((ch >= 2) ? ip[1] : ip[0]) / 32768.0f;
                    }
                    dst[oldSz + static_cast<size_t>(i) * 2] = static_cast<int16_t>(std::clamp(softLimit(fl) * 32767.0f, -32768.0f, 32767.0f));
                    dst[oldSz + static_cast<size_t>(i) * 2 + 1] = static_cast<int16_t>(std::clamp(softLimit(fr) * 32767.0f, -32768.0f, 32767.0f));
                }
            }
        }
        cap->ReleaseBuffer(nFrames);
    }
    return !dst.empty();
}

void AudioCapturer::drainPcm(std::vector<int16_t>& outMix, std::vector<int16_t>& outGame, std::vector<int16_t>& outMic,
                             bool separate, float gameVol, float micVol) {
    outMix.clear(); outGame.clear(); outMic.clear();
    bool gameInv = false, micInv = false;
    readClientFrames(gameCap_.Get(), gameFmt_, gameTmp_, gameInv);
    readClientFrames(micCap_.Get(), micFmt_, micTmp_, micInv);

    if (gameInv && wantGame_) {
        if (gameCli_) gameCli_->Stop();
        gameCap_.Reset(); gameCli_.Reset(); procLoopback_ = false;
        initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
    } else if (procLoopback_ && wantGame_ && !procSawSound_) {
        if (computePeakNorm(gameTmp_) > 0.002f) { procSawSound_ = true; procSilentTicks_ = 0; }
        else if (++procSilentTicks_ >= 150) {
            if (gameCli_) gameCli_->Stop();
            gameCap_.Reset(); gameCli_.Reset(); procLoopback_ = false; procSilentTicks_ = 0;
            initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", gameCli_, gameCap_, gameFmt_);
        }
    }
    if (micInv && wantMic_) {
        if (micCli_) micCli_->Stop();
        micCap_.Reset(); micCli_.Reset();
        initEndpoint(eCapture, 0, savedMicId_, micCli_, micCap_, micFmt_, false, &micIsVirtual_);
    } else if (wantMic_ && micCap_ && savedMicId_.empty() && micIsVirtual_ && !micSawSound_ && !triedMicFallback_) {
        // If Windows Default Mic is an inactive virtual device (e.g. closed Voicemod = 0.0000 for ~3s), switch to active hardware mic
        if (computePeakNorm(micTmp_) > 0.0005f) { micSawSound_ = true; micSilentTicks_ = 0; }
        else if (++micSilentTicks_ >= 180) {
            triedMicFallback_ = true;
            Microsoft::WRL::ComPtr<IAudioClient> altCli; Microsoft::WRL::ComPtr<IAudioCaptureClient> altCap; StreamFmt altFmt{}; bool altVirt = false;
            if (initEndpoint(eCapture, 0, L"", altCli, altCap, altFmt, true, &altVirt)) {
                if (micCli_) micCli_->Stop();
                micCli_ = std::move(altCli); micCap_ = std::move(altCap); micFmt_ = altFmt; micIsVirtual_ = altVirt;
                micAcc_.clear();
            }
        }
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
    if (!gameCap_) { scaleCopy(micAcc_, micVol, outMix); micAcc_.clear(); return; }
    if (!micCap_)  { scaleCopy(gameAcc_, gameVol, outMix); gameAcc_.clear(); return; }

    const size_t n = std::min(gameAcc_.size(), micAcc_.size());
    if (n == 0) return;
    outMix.resize(n);
    if (separate) { outGame.resize(n); outMic.resize(n); }
    for (size_t i = 0; i < n; ++i) {
        const int gs = std::clamp(static_cast<int>(gameAcc_[i] * gameVol), -32768, 32767);
        const int ms = std::clamp(static_cast<int>(micAcc_[i] * micVol), -32768, 32767);
        outMix[i] = static_cast<int16_t>(std::clamp(gs + ms, -32768, 32767));
        if (separate) { outGame[i] = static_cast<int16_t>(gs); outMic[i] = static_cast<int16_t>(ms); }
    }
    gameAcc_.erase(gameAcc_.begin(), gameAcc_.begin() + static_cast<ptrdiff_t>(n));
    micAcc_.erase(micAcc_.begin(), micAcc_.begin() + static_cast<ptrdiff_t>(n));
}

void AudioCapturer::stop() {
    if (gameCli_) gameCli_->Stop(); if (micCli_) micCli_->Stop();
    gameCap_.Reset(); gameCli_.Reset(); micCap_.Reset(); micCli_.Reset();
    gameAcc_.clear(); micAcc_.clear();
    procLoopback_ = procSawSound_ = micSawSound_ = triedMicFallback_ = micIsVirtual_ = wantGame_ = wantMic_ = false;
    procSilentTicks_ = micSilentTicks_ = 0; gamePeak_ = micPeak_ = 0.0f;
}

} // namespace snapback
