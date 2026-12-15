#include <windows.h>

#include <audioclient.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr float kInputAmplitude = 0.2f;
constexpr float kExpectedGain = 0.5011872336f;
constexpr double kPi = 3.14159265358979323846;

bool IsFloatStereo(const WAVEFORMATEX* format)
{
    if (format == nullptr || format->nChannels != 2 || format->wBitsPerSample != 32)
    {
        return false;
    }
    if (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
    {
        return true;
    }
    if (format->wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
        format->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
    {
        return false;
    }
    const auto* extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
    return extended->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
}

HRESULT FindRenderEndpoint(const std::wstring& name_fragment, IMMDevice** result)
{
    *result = nullptr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMMDeviceCollection> devices;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices);
    if (FAILED(hr))
    {
        return hr;
    }

    UINT count = 0;
    devices->GetCount(&count);
    for (UINT index = 0; index < count; ++index)
    {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> properties;
        PROPVARIANT friendly_name;
        PropVariantInit(&friendly_name);
        if (SUCCEEDED(devices->Item(index, &device)) &&
            SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) &&
            SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &friendly_name)) &&
            friendly_name.vt == VT_LPWSTR &&
            std::wstring(friendly_name.pwszVal).find(name_fragment) != std::wstring::npos)
        {
            PropVariantClear(&friendly_name);
            *result = device.Detach();
            return S_OK;
        }
        PropVariantClear(&friendly_name);
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

HRESULT DrainCapture(
    IAudioCaptureClient* capture,
    float* peak,
    UINT64* captured_frames)
{
    UINT32 packet_frames = 0;
    HRESULT hr = capture->GetNextPacketSize(&packet_frames);
    while (SUCCEEDED(hr) && packet_frames > 0)
    {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr))
        {
            return hr;
        }
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0)
        {
            const float* samples = reinterpret_cast<const float*>(data);
            for (UINT32 sample = 0; sample < frames * 2; ++sample)
            {
                *peak = (std::max)(*peak, std::abs(samples[sample]));
            }
        }
        *captured_frames += frames;
        hr = capture->ReleaseBuffer(frames);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = capture->GetNextPacketSize(&packet_frames);
    }
    return hr;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const std::wstring name_fragment = argc > 1 ? argv[1] : L"Steam Streaming Speakers";
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr))
    {
        std::wcerr << L"FAIL CoInitializeEx: 0x" << std::hex << hr << L"\n";
        return 1;
    }

    ComPtr<IMMDevice> endpoint;
    hr = FindRenderEndpoint(name_fragment, &endpoint);
    if (FAILED(hr))
    {
        std::wcerr << L"FAIL endpoint not found: " << name_fragment << L"\n";
        CoUninitialize();
        return 1;
    }

    ComPtr<IAudioClient> render_client;
    ComPtr<IAudioClient> capture_client;
    endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &render_client);
    endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &capture_client);
    WAVEFORMATEX* mix_format = nullptr;
    hr = render_client->GetMixFormat(&mix_format);
    if (FAILED(hr) || !IsFloatStereo(mix_format))
    {
        std::wcerr << L"FAIL endpoint mix format is not stereo float32.\n";
        CoTaskMemFree(mix_format);
        CoUninitialize();
        return 1;
    }

    constexpr REFERENCE_TIME kBufferDuration = 10000000;
    hr = render_client->Initialize(
        AUDCLNT_SHAREMODE_SHARED, 0, kBufferDuration, 0, mix_format, nullptr);
    if (SUCCEEDED(hr))
    {
        hr = capture_client->Initialize(
            AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, kBufferDuration, 0, mix_format, nullptr);
    }
    if (FAILED(hr))
    {
        std::wcerr << L"FAIL IAudioClient::Initialize: 0x" << std::hex << hr << L"\n";
        CoTaskMemFree(mix_format);
        CoUninitialize();
        return 1;
    }

    ComPtr<IAudioRenderClient> render;
    ComPtr<IAudioCaptureClient> capture;
    render_client->GetService(IID_PPV_ARGS(&render));
    capture_client->GetService(IID_PPV_ARGS(&capture));
    UINT32 buffer_frames = 0;
    render_client->GetBufferSize(&buffer_frames);
    UINT64 submitted_frames = 0;
    const UINT64 tone_frames = mix_format->nSamplesPerSec;
    BYTE* buffer = nullptr;
    hr = render->GetBuffer(buffer_frames, &buffer);
    if (SUCCEEDED(hr))
    {
        float* samples = reinterpret_cast<float*>(buffer);
        for (UINT32 frame = 0; frame < buffer_frames; ++frame)
        {
            const float value = kInputAmplitude *
                static_cast<float>(std::sin(2.0 * kPi * 440.0 * frame / mix_format->nSamplesPerSec));
            samples[frame * 2] = value;
            samples[frame * 2 + 1] = value;
        }
        submitted_frames = buffer_frames;
        hr = render->ReleaseBuffer(buffer_frames, 0);
    }
    if (SUCCEEDED(hr))
    {
        hr = capture_client->Start();
    }
    if (SUCCEEDED(hr))
    {
        hr = render_client->Start();
    }
    if (FAILED(hr))
    {
        std::wcerr << L"FAIL stream start: 0x" << std::hex << hr << L"\n";
        CoTaskMemFree(mix_format);
        CoUninitialize();
        return 1;
    }

    float captured_peak = 0.0f;
    UINT64 captured_frames = 0;
    const ULONGLONG stop_at = GetTickCount64() + 1500;
    while (GetTickCount64() < stop_at)
    {
        UINT32 padding = 0;
        if (SUCCEEDED(render_client->GetCurrentPadding(&padding)) && submitted_frames < tone_frames)
        {
            const UINT32 available = buffer_frames - padding;
            const UINT32 frames = static_cast<UINT32>(
                (std::min)(static_cast<UINT64>(available), tone_frames - submitted_frames));
            if (frames > 0 && SUCCEEDED(render->GetBuffer(frames, &buffer)))
            {
                float* samples = reinterpret_cast<float*>(buffer);
                for (UINT32 frame = 0; frame < frames; ++frame)
                {
                    const UINT64 absolute_frame = submitted_frames + frame;
                    const float value = kInputAmplitude * static_cast<float>(
                        std::sin(2.0 * kPi * 440.0 * absolute_frame / mix_format->nSamplesPerSec));
                    samples[frame * 2] = value;
                    samples[frame * 2 + 1] = value;
                }
                render->ReleaseBuffer(frames, 0);
                submitted_frames += frames;
            }
        }
        DrainCapture(capture.Get(), &captured_peak, &captured_frames);
        Sleep(5);
    }
    render_client->Stop();
    capture_client->Stop();
    DrainCapture(capture.Get(), &captured_peak, &captured_frames);

    const float expected_peak = kInputAmplitude * kExpectedGain;
    std::cout << "endpoint=Steam Streaming Speakers"
              << " submittedPeak=" << kInputAmplitude
              << " expectedApoPeak=" << expected_peak
              << " capturedPeak=" << captured_peak
              << " capturedFrames=" << captured_frames << "\n";
    CoTaskMemFree(mix_format);
    CoUninitialize();

    if (captured_peak < expected_peak * 0.70f || captured_peak > expected_peak * 1.30f)
    {
        std::cerr << "FAIL captured peak does not demonstrate the APO -6 dB gain.\n";
        return 1;
    }
    std::cout << "PASS captured shared-mode render level matches the APO -6 dB gain.\n";
    return 0;
}
