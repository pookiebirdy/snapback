// audio_tools.cpp — C++20, Windows 10/11 x64. WASAPI mic enumerator, WAV stem export, render sink.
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
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace snapback {

std::vector<MicDevice> enumerateMicDevices() {
    std::vector<MicDevice> out = {{L"", L"Default Microphone"}};
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en; Microsoft::WRL::ComPtr<IMMDeviceCollection> col;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) return out;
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
bool writeWavFile(const std::wstring& path, const std::vector<uint8_t>& pcm) {
    if (pcm.empty()) return false;
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc); if (!ofs) return false;
    uint8_t hdr[44]{};
    auto w32 = [&](size_t o, uint32_t v) { std::memcpy(hdr + o, &v, 4); };
    auto w16 = [&](size_t o, uint16_t v) { std::memcpy(hdr + o, &v, 2); };
    const uint32_t sz = static_cast<uint32_t>(pcm.size());
    std::memcpy(hdr, "RIFF", 4); w32(4, sz + 36); std::memcpy(hdr + 8, "WAVEfmt ", 8);
    w32(16, 16); w16(20, 1); w16(22, 2); w32(24, 48000); w32(28, 192000); w16(32, 4); w16(34, 16);
    std::memcpy(hdr + 36, "data", 4); w32(40, sz);
    ofs.write(reinterpret_cast<const char*>(hdr), 44); ofs.write(reinterpret_cast<const char*>(pcm.data()), pcm.size());
    return ofs.good();
}
} // namespace

int exportAudioStemsWav(const std::wstring& mp4Path) {
    if (mp4Path.empty()) return 0;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(mp4Path.c_str(), nullptr, &reader))) return 0;
    std::vector<DWORD> audStreams;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt, pcm; if (FAILED(reader->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj)) && maj == MFMediaType_Audio && audStreams.size() < 2) {
            MFCreateMediaType(&pcm); pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            if (SUCCEEDED(reader->SetCurrentMediaType(i, nullptr, pcm.Get()))) audStreams.push_back(i);
        }
    }
    if (audStreams.empty()) return 0;
    for (DWORD i = 0; i < 8; ++i) reader->SetStreamSelection(i, FALSE);
    for (DWORD s : audStreams) reader->SetStreamSelection(s, TRUE);
    std::vector<std::vector<uint8_t>> pcms(audStreams.size()); std::vector<bool> done(audStreams.size(), false);
    auto allDone = [&]() { for (bool d : done) if (!d) return false; return true; };
    for (int iter = 0; iter < 500000 && !allDone(); ++iter) {
        DWORD strm = 0, fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &strm, &fl, &ts, &samp))) break;
        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            bool hit = false; for (size_t k = 0; k < audStreams.size(); ++k) if (strm == audStreams[k]) { done[k] = true; hit = true; }
            if (!hit || (fl & MF_SOURCE_READERF_ERROR)) break;
            continue;
        }
        if (!samp) continue;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf; BYTE* p = nullptr; DWORD len = 0;
        if (FAILED(samp->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
        for (size_t k = 0; k < audStreams.size(); ++k) if (strm == audStreams[k]) pcms[k].insert(pcms[k].end(), p, p + len);
        buf->Unlock();
    }
    const std::filesystem::path src(mp4Path), stem = src.parent_path() / src.stem();
    int written = 0;
    for (size_t k = 0; k < audStreams.size(); ++k) {
        const wchar_t* tag = (audStreams.size() == 1) ? L"_audio.wav" : (k == 0 ? L"_game.wav" : L"_mic.wav");
        if (writeWavFile(stem.wstring() + tag, pcms[k])) ++written;
    }
    return written;
}
} // namespace trim

namespace detail {
bool openWasapiRender(Microsoft::WRL::ComPtr<IAudioClient>& aCli, Microsoft::WRL::ComPtr<IAudioRenderClient>& aRen, UINT32& bufFrames) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en; Microsoft::WRL::ComPtr<IMMDevice> dev;
    WAVEFORMATEX wfx{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(aCli.ReleaseAndGetAddressOf()))) ||
        FAILED(aCli->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, &wfx, nullptr))) {
        aCli.Reset(); return false;
    }
    aCli->GetBufferSize(&bufFrames); aCli->GetService(IID_PPV_ARGS(&aRen)); aCli->Start(); return aRen != nullptr;
}
void writeWasapiStereo(IAudioClient* cli, IAudioRenderClient* ren, UINT32 bufF, const int16_t* s16, UINT32 totalF, float vol) {
    for (UINT32 sent = 0; sent < totalF;) {
        UINT32 pad = 0; cli->GetCurrentPadding(&pad);
        const UINT32 avail = (bufF > pad) ? (bufF - pad) : 0;
        if (avail == 0) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); continue; }
        const UINT32 take = std::min(avail, totalF - sent); BYTE* dst = nullptr;
        if (SUCCEEDED(ren->GetBuffer(take, &dst))) {
            auto* d16 = reinterpret_cast<int16_t*>(dst);
            for (UINT32 i = 0; i < take * 2; ++i) d16[i] = static_cast<int16_t>(std::clamp(static_cast<int>(s16[sent * 2 + i] * vol), -32768, 32767));
            ren->ReleaseBuffer(take, 0);
        }
        sent += take;
    }
}
} // namespace detail
} // namespace snapback
