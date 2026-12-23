// audio_loopback.cpp — C++20, Windows 10/11 x64. Process loopback, mic capture, drift-guarded aligned PCM.
#include "audio_loopback.hpp"

#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <atomic>
#include <cstring>

namespace snapback {
namespace {

WAVEFORMATEX makePcm48kStereo() {
    WAVEFORMATEX w{}; w.wFormatTag = WAVE_FORMAT_PCM; w.nChannels = 2; w.nSamplesPerSec = 48000;
    w.wBitsPerSample = 16; w.nBlockAlign = 4; w.nAvgBytesPerSec = 192000; return w;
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

} // namespace

bool AudioCapturer::initProcessLoopback(uint32_t pid, const WAVEFORMATEX& wfx) {
    if (pid == 0) return false;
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
                SUCCEEDED(gameCli_->GetService(IID_PPV_ARGS(&gameCap_))) && SUCCEEDED(gameCli_->Start())) ok = true;
        }
    }
    h->Release(); CloseHandle(ev);
    if (!ok) { gameCap_.Reset(); gameCli_.Reset(); }
    return ok;
}

bool AudioCapturer::initEndpoint(int dataFlow, DWORD flags, const std::wstring& devId, const WAVEFORMATEX& wfx,
                                 Microsoft::WRL::ComPtr<IAudioClient>& cli, Microsoft::WRL::ComPtr<IAudioCaptureClient>& cap) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en; Microsoft::WRL::ComPtr<IMMDevice> dev;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;
    if (devId.empty() || FAILED(en->GetDevice(devId.c_str(), &dev))) {
        if (FAILED(en->GetDefaultAudioEndpoint(static_cast<EDataFlow>(dataFlow), dataFlow == eRender ? eConsole : eCommunications, &dev))) return false;
    }
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(cli.ReleaseAndGetAddressOf())))) return false;
    const DWORD fl = flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 10000000, 0, &wfx, nullptr)) ||
        FAILED(cli->GetService(IID_PPV_ARGS(&cap))) || FAILED(cli->Start())) { cap.Reset(); cli.Reset(); return false; }
    return true;
}

bool AudioCapturer::start(uint32_t targetPid, bool gameAudio, bool processOnly, bool captureMic, const std::wstring& micId) {
    stop();
    const WAVEFORMATEX wfx = makePcm48kStereo();
    if (gameAudio) {
        if (processOnly && initProcessLoopback(targetPid, wfx)) procLoopback_ = true;
        else initEndpoint(eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, L"", wfx, gameCli_, gameCap_);
    }
    if (captureMic) initEndpoint(eCapture, 0, micId, wfx, micCli_, micCap_);
    return gameCap_ != nullptr || micCap_ != nullptr;
}

void AudioCapturer::readClientFrames(IAudioCaptureClient* cap, std::vector<int16_t>& dst) {
    dst.clear(); if (!cap) return; UINT32 pktFrames = 0;
    while (SUCCEEDED(cap->GetNextPacketSize(&pktFrames)) && pktFrames > 0) {
        BYTE* data = nullptr; UINT32 nFrames = 0; DWORD flags = 0;
        if (FAILED(cap->GetBuffer(&data, &nFrames, &flags, nullptr, nullptr))) break;
        const size_t oldSz = dst.size(); dst.resize(oldSz + static_cast<size_t>(nFrames) * 2, 0);
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0 && data) std::memcpy(dst.data() + oldSz, data, static_cast<size_t>(nFrames) * 4);
        cap->ReleaseBuffer(nFrames);
    }
}

void AudioCapturer::drainPcm(std::vector<int16_t>& outMain, std::vector<int16_t>& outMic, bool separate, float gameVol, float micVol) {
    outMain.clear(); outMic.clear();
    readClientFrames(gameCap_.Get(), gameTmp_); gameAcc_.insert(gameAcc_.end(), gameTmp_.begin(), gameTmp_.end());
    readClientFrames(micCap_.Get(), micTmp_);   micAcc_.insert(micAcc_.end(), micTmp_.begin(), micTmp_.end());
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
    gameAcc_.clear(); micAcc_.clear(); procLoopback_ = false;
}

} // namespace snapback
