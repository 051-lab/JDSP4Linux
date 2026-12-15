#include <windows.h>

#include <audiomediatype.h>

#include <new>

namespace
{
class SimpleUncompressedAudioMediaType final : public IAudioMediaType
{
public:
    explicit SimpleUncompressedAudioMediaType(const UNCOMPRESSEDAUDIOFORMAT& format)
        : format_(format)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr)
        {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid != IID_IUnknown && riid != __uuidof(IAudioMediaType))
        {
            return E_NOINTERFACE;
        }

        *object = static_cast<IAudioMediaType*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG remaining = InterlockedDecrement(&ref_count_);
        if (remaining == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(remaining);
    }

    HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL* compressed) override
    {
        if (compressed == nullptr)
        {
            return E_POINTER;
        }
        *compressed = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType* other, DWORD* flags) override
    {
        if (other == nullptr || flags == nullptr)
        {
            return E_POINTER;
        }

        UNCOMPRESSEDAUDIOFORMAT other_format{};
        const HRESULT result = other->GetUncompressedAudioFormat(&other_format);
        if (FAILED(result))
        {
            return result;
        }

        *flags = 0;
        if (format_.guidFormatType == other_format.guidFormatType)
        {
            *flags |= AUDIOMEDIATYPE_EQUAL_FORMAT_TYPES;
        }
        if (format_.dwSamplesPerFrame == other_format.dwSamplesPerFrame &&
            format_.dwBytesPerSampleContainer == other_format.dwBytesPerSampleContainer &&
            format_.dwValidBitsPerSample == other_format.dwValidBitsPerSample &&
            format_.fFramesPerSecond == other_format.fFramesPerSecond &&
            format_.dwChannelMask == other_format.dwChannelMask)
        {
            *flags |= AUDIOMEDIATYPE_EQUAL_FORMAT_DATA;
        }
        return S_OK;
    }

    const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() override
    {
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(
        UNCOMPRESSEDAUDIOFORMAT* format) override
    {
        if (format == nullptr)
        {
            return E_POINTER;
        }
        *format = format_;
        return S_OK;
    }

private:
    volatile LONG ref_count_ = 1;
    UNCOMPRESSEDAUDIOFORMAT format_{};
};
} // namespace

extern "C" HRESULT STDAPICALLTYPE CreateAudioMediaTypeFromUncompressedAudioFormat(
    const UNCOMPRESSEDAUDIOFORMAT* format,
    IAudioMediaType** media_type)
{
    if (format == nullptr || media_type == nullptr)
    {
        return E_POINTER;
    }

    *media_type = new (std::nothrow) SimpleUncompressedAudioMediaType(*format);
    return *media_type == nullptr ? E_OUTOFMEMORY : S_OK;
}
