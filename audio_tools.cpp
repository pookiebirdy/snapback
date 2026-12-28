// audio_tools.cpp — C++20, Windows 10/11 x64. WASAPI mic enum, streaming WAV stems, cancellable render sink.
#include "audio_loopback.hpp"
#include "mf_trim.hpp"

#include <windows.h>
#include <audioclient.h>
#include <initguid.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace snapback {

std::vector<MicDevice> enumerateMicDevices() {
    std::vector<MicDevice> out = {{L"", L"Default Microphone"}};
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en; Microsoft::WRL::ComPtr<IMMDeviceCollection> col;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return out;
    Microsoft::WRL::ComPtr<IMMDevice> defDev;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &defDev)) && defDev) {
        Microsoft::WRL::ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(defDev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
            PROPVARIANT pv{}; PropVariantInit(&pv);
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
                out[0].name = std::wstring(L"Default (") + pv.pwszVal + L")";
            PropVariantClear(&pv);
        }
    }
    if (FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) return out;
    UINT count = 0; col->GetCount(&count);
    for (UINT i = 0; i < count && i < 12; ++i) {
        Microsoft::WRL::ComPtr<IMMDevice> dev; Microsoft::WRL::ComPtr<IPropertyStore> ps;
        if (FAILED(col->Item(i, &dev))) continue;
        LPWSTR rawId = nullptr; if (FAILED(dev->GetId(&rawId)) || !rawId) continue;
        std::wstring id(rawId), name = L"Microphone " + std::to_wstring(i + 1); CoTaskMemFree(rawId);
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
            PROPVARIANT pv{}; PropVariantInit(&pv);
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) name = pv.pwszVal;
            PropVariantClear(&pv);
        }
        out.push_back({std::move(id), std::move(name)});
    }
    return out;
}

namespace trim {
namespace {

void writeWavHeader(std::ofstream& ofs, uint32_t dataBytes) {
    uint8_t hdr[44]{};
    auto w32 = [&](size_t o, uint32_t v) { std::memcpy(hdr + o, &v, 4); };
    auto w16 = [&](size_t o, uint16_t v) { std::memcpy(hdr + o, &v, 2); };
    std::memcpy(hdr, "RIFF", 4); w32(4, dataBytes + 36); std::memcpy(hdr + 8, "WAVEfmt ", 8);
    w32(16, 16); w16(20, 1); w16(22, 2); w32(24, 48000); w32(28, 192000); w16(32, 4); w16(34, 16);
    std::memcpy(hdr + 36, "data", 4); w32(40, dataBytes);
    ofs.seekp(0, std::ios::beg);
    ofs.write(reinterpret_cast<const char*>(hdr), 44);
}

} // namespace

int exportAudioStemsWav(const std::wstring& mp4Path, double inSec, double outSec) {
    if (mp4Path.empty()) return 0;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(mp4Path.c_str(), nullptr, &reader))) return 0;
    std::vector<DWORD> audStreams;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt, pcm; if (FAILED(reader->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj)) && maj == MFMediaType_Audio && audStreams.size() < 3) {
            MFCreateMediaType(&pcm); pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            if (SUCCEEDED(reader->SetCurrentMediaType(i, nullptr, pcm.Get()))) audStreams.push_back(i);
        }
    }
    if (audStreams.empty()) return 0;
    // 3-track layout (Track 1=Mix, Track 2=Game, Track 3=Mic): export the 2 clean isolated stems (Game + Mic)
    if (audStreams.size() == 3) audStreams.erase(audStreams.begin());
    for (DWORD i = 0; i < 8; ++i) reader->SetStreamSelection(i, FALSE);
    for (DWORD s : audStreams) reader->SetStreamSelection(s, TRUE);

    const bool hasRange = (inSec > 0.05 || outSec > 0.0);
    const int64_t in100 = static_cast<int64_t>(std::max(0.0, inSec) * 10000000.0);
    const int64_t out100 = (outSec > inSec + 0.1) ? static_cast<int64_t>(outSec * 10000000.0) : INT64_MAX;
    if (inSec > 0.05) {
        PROPVARIANT sp{}; InitPropVariantFromInt64(in100, &sp);
        reader->SetCurrentPosition(GUID_NULL, sp); PropVariantClear(&sp);
    }

    const std::filesystem::path src(mp4Path), stem = src.parent_path() / src.stem();
    std::vector<std::ofstream> files(audStreams.size());
    std::vector<std::wstring> paths(audStreams.size());
    std::vector<uint32_t> bytesWritten(audStreams.size(), 0);
    std::vector<bool> done(audStreams.size(), false);
    for (size_t k = 0; k < audStreams.size(); ++k) {
        const wchar_t* tag = (audStreams.size() == 1) ? L"_audio.wav" : (k == 0 ? L"_game.wav" : L"_mic.wav");
        paths[k] = stem.wstring() + tag;
        files[k].open(paths[k], std::ios::binary | std::ios::trunc);
        if (files[k]) writeWavHeader(files[k], 0); else done[k] = true;
    }

    auto allDone = [&]() { for (bool d : done) if (!d) return false; return true; };
    for (int iter = 0; iter < 500000 && !allDone(); ++iter) {
        DWORD strm = 0, fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &strm, &fl, &ts, &samp))) break;
        if ((fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) || (hasRange && samp && ts > out100)) {
            bool hit = false; for (size_t k = 0; k < audStreams.size(); ++k) if (strm == audStreams[k]) { done[k] = true; reader->SetStreamSelection(strm, FALSE); hit = true; }
            if (!hit || (fl & MF_SOURCE_READERF_ERROR)) break;
            continue;
        }
        if (!samp || (hasRange && ts < in100 - 200000LL)) continue;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf; BYTE* p = nullptr; DWORD len = 0;
        if (FAILED(samp->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
        for (size_t k = 0; k < audStreams.size(); ++k) {
            if (strm == audStreams[k] && files[k]) {
                files[k].write(reinterpret_cast<const char*>(p), len);
                bytesWritten[k] += len;
            }
        }
        buf->Unlock();
    }

    int written = 0;
    std::error_code ec;
    for (size_t k = 0; k < audStreams.size(); ++k) {
        if (files[k] && bytesWritten[k] > 0) {
            writeWavHeader(files[k], bytesWritten[k]);
            files[k].close();
            ++written;
        } else {
            files[k].close();
            std::filesystem::remove(paths[k], ec);
        }
    }
    return written;
}

} // namespace trim

namespace detail {

bool openWasapiRender(Microsoft::WRL::ComPtr<IAudioClient>& aCli,
                      Microsoft::WRL::ComPtr<IAudioRenderClient>& aRen,
                      UINT32& bufFrames, uint32_t bufferMs) {
    aCli.Reset();
    aRen.Reset();
    bufFrames = 0;

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en;
    Microsoft::WRL::ComPtr<IMMDevice> dev;
    WAVEFORMATEX wfx{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    const uint32_t clampedMs = std::clamp(bufferMs, 20u, 500u);
    const REFERENCE_TIME hnsDur = static_cast<REFERENCE_TIME>(clampedMs) * 10000LL;

    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(aCli.ReleaseAndGetAddressOf()))) ||
        FAILED(aCli->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                hnsDur, 0, &wfx, nullptr))) {
        aCli.Reset();
        return false;
    }

    if (FAILED(aCli->GetBufferSize(&bufFrames)) || bufFrames == 0 ||
        FAILED(aCli->GetService(IID_PPV_ARGS(&aRen))) || !aRen) {
        aRen.Reset();
        aCli.Reset();
        bufFrames = 0;
        return false;
    }
    return true;
}

bool writeWasapiStereo(IAudioClient* cli, IAudioRenderClient* ren, UINT32 bufF,
                       const int16_t* s16, UINT32 totalF, float vol,
                       const std::atomic<bool>& stopFlag,
                       const std::atomic<uint64_t>* cancelGen, uint64_t expectedGen) {
    if (!cli || !ren || !s16 || bufF == 0) return false;
    if (totalF == 0) return true;

    auto cancelled = [&]() -> bool {
        return stopFlag.load(std::memory_order_relaxed) ||
               (cancelGen != nullptr && cancelGen->load(std::memory_order_relaxed) != expectedGen);
    };

    const bool unityGain = std::abs(vol - 1.0f) < 0.001f;
    const bool mutedGain = vol <= 0.0001f;
    int stalls = 0;

    for (UINT32 sent = 0; sent < totalF;) {
        if (cancelled()) return false;

        UINT32 pad = 0;
        const HRESULT hrPad = cli->GetCurrentPadding(&pad);
        if (FAILED(hrPad) || hrPad == AUDCLNT_E_DEVICE_INVALIDATED) return false;

        const UINT32 avail = (bufF > pad) ? (bufF - pad) : 0;
        if (avail == 0) {
            if (++stalls > 80) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        stalls = 0;

        const UINT32 take = std::min(avail, totalF - sent);
        BYTE* dst = nullptr;
        const HRESULT hrBuf = ren->GetBuffer(take, &dst);
        if (FAILED(hrBuf) || hrBuf == AUDCLNT_E_DEVICE_INVALIDATED || !dst) return false;

        auto* d16 = reinterpret_cast<int16_t*>(dst);
        const size_t base = static_cast<size_t>(sent) * 2;
        if (unityGain) {
            std::memcpy(d16, s16 + base, static_cast<size_t>(take) * 4);
        } else if (mutedGain) {
            std::memset(d16, 0, static_cast<size_t>(take) * 4);
        } else {
            const size_t nSamples = static_cast<size_t>(take) * 2;
            for (size_t i = 0; i < nSamples; ++i) {
                const float scaled = static_cast<float>(s16[base + i]) * vol;
                const int rounded = static_cast<int>(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
                d16[i] = static_cast<int16_t>(std::clamp(rounded, -32768, 32767));
            }
        }

        const HRESULT hrRel = ren->ReleaseBuffer(take, 0);
        if (FAILED(hrRel) || hrRel == AUDCLNT_E_DEVICE_INVALIDATED) return false;
        sent += take;
    }
    return true;
}

} // namespace detail
} // namespace snapback
