#include <windows.h>

#include <audioengineextensionapo.h>
#include <baseaudioprocessingobject.h>
#include <objbase.h>
#include <TraceLoggingProvider.h>

#include <new>

#include "JamesDspApoIds.h"

namespace
{
constexpr FLOAT32 kAudibleSpikeGain = 0.5011872336f; // -6 dB.

volatile LONG g_activeObjects = 0;
volatile LONG g_serverLocks = 0;
volatile LONG g_traceRegistered = FALSE;
INIT_ONCE g_traceInit = INIT_ONCE_STATIC_INIT;

TRACELOGGING_DEFINE_PROVIDER(
    g_jamesDspApoTraceProvider,
    "Audio4Linux.JamesDspApo",
    (0xf23d0f61, 0x5461, 0x4c6a, 0x9f, 0x28, 0x47, 0x0d, 0x6f, 0x10, 0x0e, 0x7a));

BOOL CALLBACK RegisterTraceProvider(PINIT_ONCE, PVOID, PVOID*)
{
    if (TraceLoggingRegister(g_jamesDspApoTraceProvider) == ERROR_SUCCESS)
    {
        InterlockedExchange(&g_traceRegistered, TRUE);
    }
    return TRUE;
}

void EnsureTraceProvider()
{
    InitOnceExecuteOnce(&g_traceInit, RegisterTraceProvider, nullptr, nullptr);
}

const wchar_t* InitializationPayloadName(UINT32 data_size, const BYTE* data)
{
    if (data_size == 0 && data == nullptr)
    {
        return L"StandaloneSmokeTest";
    }
    if (data_size == sizeof(APOInitSystemEffects3))
    {
        return L"APOInitSystemEffects3";
    }
    if (data_size == sizeof(APOInitSystemEffects2))
    {
        return L"APOInitSystemEffects2";
    }
    if (data_size == sizeof(APOInitSystemEffects))
    {
        return L"APOInitSystemEffects";
    }
    return L"Unknown";
}

#pragma warning(push)
#pragma warning(disable : 4815) // CRegAPOProperties<1> uses a zero-length trailing IID array.
const AVRT_DATA CRegAPOProperties<1> kRegistrationProperties(
    CLSID_JamesDspApo,
    L"JamesDSP Community APO Spike",
    L"GPL-licensed JamesDSP community Windows port",
    0,
    1,
    __uuidof(IAudioProcessingObject),
    static_cast<APO_FLAG>(APO_FLAG_DEFAULT | APO_FLAG_INPLACE),
    1,
    1,
    1,
    1);
#pragma warning(pop)

class JamesDspApo final : public CBaseAudioProcessingObject, public IAudioSystemEffects3
{
public:
    JamesDspApo()
        : CBaseAudioProcessingObject(kRegistrationProperties)
    {
        InterlockedIncrement(&g_activeObjects);
        EnsureTraceProvider();
        TraceLoggingWrite(g_jamesDspApoTraceProvider, "ApoConstructed");
    }

    ~JamesDspApo() override
    {
        EnsureTraceProvider();
        TraceLoggingWrite(g_jamesDspApoTraceProvider, "ApoDestroyed");
        CloseChangeEvent();
        InterlockedDecrement(&g_activeObjects);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr)
        {
            return E_POINTER;
        }

        *object = nullptr;
        if (riid == IID_IUnknown || riid == __uuidof(IAudioProcessingObject))
        {
            *object = static_cast<IAudioProcessingObject*>(this);
        }
        else if (riid == __uuidof(IAudioProcessingObjectRT))
        {
            *object = static_cast<IAudioProcessingObjectRT*>(this);
        }
        else if (riid == __uuidof(IAudioProcessingObjectConfiguration))
        {
            *object = static_cast<IAudioProcessingObjectConfiguration*>(this);
        }
        else if (riid == __uuidof(IAudioSystemEffects) ||
                 riid == __uuidof(IAudioSystemEffects2) ||
                 riid == __uuidof(IAudioSystemEffects3))
        {
            *object = static_cast<IAudioSystemEffects3*>(this);
        }
        else
        {
            EnsureTraceProvider();
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "QueryInterfaceUnsupported",
                TraceLoggingGuid(riid, "riid"));
            return E_NOINTERFACE;
        }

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

    HRESULT STDMETHODCALLTYPE Initialize(UINT32 data_size, BYTE* data) override
    {
        EnsureTraceProvider();
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "InitializeBegin",
            TraceLoggingUInt32(data_size, "dataSize"),
            TraceLoggingWideString(InitializationPayloadName(data_size, data), "payload"));

        if (m_bIsInitialized)
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "InitializeEnd",
                TraceLoggingHexUInt32(static_cast<UINT32>(APOERR_ALREADY_INITIALIZED), "hr"));
            return APOERR_ALREADY_INITIALIZED;
        }

        if (data_size == 0 && data == nullptr)
        {
            // Standalone validation uses this path; the audio engine supplies a system-effects payload.
            m_bIsInitialized = true;
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "InitializeEnd",
                TraceLoggingHexUInt32(static_cast<UINT32>(S_OK), "hr"));
            return S_OK;
        }

        GUID processing_mode = GUID_NULL;
        HRESULT result = E_INVALIDARG;
        if (data_size == sizeof(APOInitSystemEffects3))
        {
            result = ValidateInitializeParameters(
                data_size, data, CLSID_JamesDspApo, sizeof(APOInitSystemEffects3));
            if (SUCCEEDED(result))
            {
                const auto* initialization = reinterpret_cast<const APOInitSystemEffects3*>(data);
                processing_mode = initialization->AudioProcessingMode;
            }
        }
        else if (data_size == sizeof(APOInitSystemEffects2))
        {
            result = ValidateInitializeParameters(
                data_size, data, CLSID_JamesDspApo, sizeof(APOInitSystemEffects2));
            if (SUCCEEDED(result))
            {
                const auto* initialization = reinterpret_cast<const APOInitSystemEffects2*>(data);
                processing_mode = initialization->AudioProcessingMode;
            }
        }
        else if (data_size == sizeof(APOInitSystemEffects))
        {
            result = ValidateInitializeParameters(
                data_size, data, CLSID_JamesDspApo, sizeof(APOInitSystemEffects));
            processing_mode = AUDIO_SIGNALPROCESSINGMODE_DEFAULT;
        }

        if (FAILED(result))
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "InitializeEnd",
                TraceLoggingHexUInt32(static_cast<UINT32>(result), "hr"));
            return result;
        }
        if (!IsSupportedProcessingMode(processing_mode))
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "InitializeUnsupportedProcessingMode",
                TraceLoggingGuid(processing_mode, "processingMode"));
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "InitializeEnd",
                TraceLoggingHexUInt32(static_cast<UINT32>(E_INVALIDARG), "hr"));
            return E_INVALIDARG;
        }

        m_bIsInitialized = true;
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "InitializeEnd",
            TraceLoggingHexUInt32(static_cast<UINT32>(S_OK), "hr"),
            TraceLoggingGuid(processing_mode, "processingMode"));
        return S_OK;
    }

    void STDMETHODCALLTYPE APOProcess(
        UINT32 input_count,
        APO_CONNECTION_PROPERTY** inputs,
        UINT32 output_count,
        APO_CONNECTION_PROPERTY** outputs) override
    {
        ASSERT_REALTIME();

        if (input_count != 1 || output_count != 1 || inputs == nullptr || outputs == nullptr ||
            inputs[0] == nullptr || outputs[0] == nullptr)
        {
            return;
        }

        APO_CONNECTION_PROPERTY* const input = inputs[0];
        APO_CONNECTION_PROPERTY* const output = outputs[0];
        output->u32ValidFrameCount = input->u32ValidFrameCount;

        if (input->u32BufferFlags == BUFFER_INVALID)
        {
            output->u32BufferFlags = BUFFER_INVALID;
            output->u32ValidFrameCount = 0;
            return;
        }

        FLOAT32* const output_samples = reinterpret_cast<FLOAT32*>(output->pBuffer);
        const FLOAT32* const input_samples = reinterpret_cast<const FLOAT32*>(input->pBuffer);
        const UINT32 sample_count = input->u32ValidFrameCount * 2;

        if (input->u32BufferFlags == BUFFER_SILENT)
        {
            if (output->pBuffer != input->pBuffer)
            {
                for (UINT32 sample = 0; sample < sample_count; ++sample)
                {
                    output_samples[sample] = 0.0f;
                }
            }
            output->u32BufferFlags = BUFFER_SILENT;
            return;
        }

        const bool enabled = InterlockedCompareExchange(&gain_enabled_, TRUE, TRUE) != FALSE;
        const FLOAT32 gain = enabled ? kAudibleSpikeGain : 1.0f;
        for (UINT32 sample = 0; sample < sample_count; ++sample)
        {
            output_samples[sample] = input_samples[sample] * gain;
        }
        output->u32BufferFlags = BUFFER_VALID;
    }

    HRESULT STDMETHODCALLTYPE GetEffectsList(
        LPGUID* effects,
        UINT* effect_count,
        HANDLE event) override
    {
        if (effects == nullptr || effect_count == nullptr)
        {
            return E_POINTER;
        }

        *effects = nullptr;
        *effect_count = 0;
        const HRESULT event_result = ReplaceChangeEvent(event);
        if (FAILED(event_result))
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "GetEffectsList",
                TraceLoggingHexUInt32(static_cast<UINT32>(event_result), "hr"));
            return event_result;
        }

        if (InterlockedCompareExchange(&gain_enabled_, TRUE, TRUE) == FALSE)
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "GetEffectsList",
                TraceLoggingUInt32(0, "effectCount"));
            return S_OK;
        }

        LPGUID result = static_cast<LPGUID>(CoTaskMemAlloc(sizeof(GUID)));
        if (result == nullptr)
        {
            return E_OUTOFMEMORY;
        }
        result[0] = JamesDspGainEffectId;
        *effects = result;
        *effect_count = 1;
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "GetEffectsList",
            TraceLoggingUInt32(*effect_count, "effectCount"));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetControllableSystemEffectsList(
        AUDIO_SYSTEMEFFECT** effects,
        UINT* effect_count,
        HANDLE event) override
    {
        if (effects == nullptr || effect_count == nullptr)
        {
            return E_POINTER;
        }

        *effects = nullptr;
        *effect_count = 0;
        const HRESULT event_result = ReplaceChangeEvent(event);
        if (FAILED(event_result))
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "GetControllableSystemEffectsList",
                TraceLoggingHexUInt32(static_cast<UINT32>(event_result), "hr"));
            return event_result;
        }

        AUDIO_SYSTEMEFFECT* result =
            static_cast<AUDIO_SYSTEMEFFECT*>(CoTaskMemAlloc(sizeof(AUDIO_SYSTEMEFFECT)));
        if (result == nullptr)
        {
            return E_OUTOFMEMORY;
        }

        result[0].id = JamesDspGainEffectId;
        result[0].canSetState = TRUE;
        result[0].state = InterlockedCompareExchange(&gain_enabled_, TRUE, TRUE) != FALSE
            ? AUDIO_SYSTEMEFFECT_STATE_ON
            : AUDIO_SYSTEMEFFECT_STATE_OFF;
        *effects = result;
        *effect_count = 1;
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "GetControllableSystemEffectsList",
            TraceLoggingUInt32(*effect_count, "effectCount"),
            TraceLoggingBool(result[0].state == AUDIO_SYSTEMEFFECT_STATE_ON, "gainEnabled"));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetAudioSystemEffectState(
        GUID effect_id,
        AUDIO_SYSTEMEFFECT_STATE state) override
    {
        if (effect_id != JamesDspGainEffectId)
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "SetAudioSystemEffectStateRejected",
                TraceLoggingGuid(effect_id, "effectId"));
            return E_INVALIDARG;
        }
        if (state != AUDIO_SYSTEMEFFECT_STATE_OFF && state != AUDIO_SYSTEMEFFECT_STATE_ON)
        {
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "SetAudioSystemEffectStateRejected",
                TraceLoggingHexUInt32(static_cast<UINT32>(E_INVALIDARG), "hr"));
            return E_INVALIDARG;
        }

        const LONG enabled = state == AUDIO_SYSTEMEFFECT_STATE_ON ? TRUE : FALSE;
        const LONG prior = InterlockedExchange(&gain_enabled_, enabled);
        if (prior != enabled)
        {
            SignalChangeEvent();
        }
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "SetAudioSystemEffectState",
            TraceLoggingBool(enabled != FALSE, "gainEnabled"));
        return S_OK;
    }

protected:
    HRESULT __fastcall ValidateDefaultAPOFormat(
        UNCOMPRESSEDAUDIOFORMAT& format,
        bool is_input) override
    {
        HRESULT result = CBaseAudioProcessingObject::ValidateDefaultAPOFormat(format, is_input);
        if (FAILED(result))
        {
            return result;
        }

        if (format.dwSamplesPerFrame != 2 ||
            format.dwBytesPerSampleContainer != sizeof(FLOAT32) ||
            format.dwValidBitsPerSample != 32 ||
            !IsEqualGUID(format.guidFormatType, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT))
        {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        return S_OK;
    }

private:
    static bool IsSupportedProcessingMode(REFGUID mode)
    {
        return mode == GUID_NULL ||
            mode == AUDIO_SIGNALPROCESSINGMODE_DEFAULT ||
            mode == AUDIO_SIGNALPROCESSINGMODE_RAW ||
            mode == AUDIO_SIGNALPROCESSINGMODE_COMMUNICATIONS ||
            mode == AUDIO_SIGNALPROCESSINGMODE_SPEECH ||
            mode == AUDIO_SIGNALPROCESSINGMODE_MEDIA ||
            mode == AUDIO_SIGNALPROCESSINGMODE_MOVIE ||
            mode == AUDIO_SIGNALPROCESSINGMODE_NOTIFICATION;
    }

    HRESULT ReplaceChangeEvent(HANDLE event)
    {
        HANDLE duplicate = nullptr;
        if (event != nullptr &&
            !DuplicateHandle(
                GetCurrentProcess(),
                event,
                GetCurrentProcess(),
                &duplicate,
                EVENT_MODIFY_STATE,
                FALSE,
                0))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        AcquireSRWLockExclusive(&event_lock_);
        HANDLE prior = change_event_;
        change_event_ = duplicate;
        ReleaseSRWLockExclusive(&event_lock_);
        if (prior != nullptr)
        {
            CloseHandle(prior);
        }
        return S_OK;
    }

    void SignalChangeEvent()
    {
        AcquireSRWLockShared(&event_lock_);
        if (change_event_ != nullptr)
        {
            SetEvent(change_event_);
        }
        ReleaseSRWLockShared(&event_lock_);
    }

    void CloseChangeEvent()
    {
        AcquireSRWLockExclusive(&event_lock_);
        HANDLE prior = change_event_;
        change_event_ = nullptr;
        ReleaseSRWLockExclusive(&event_lock_);
        if (prior != nullptr)
        {
            CloseHandle(prior);
        }
    }

    volatile LONG ref_count_ = 1;
    volatile LONG gain_enabled_ = TRUE;
    SRWLOCK event_lock_ = SRWLOCK_INIT;
    HANDLE change_event_ = nullptr;
};

class JamesDspClassFactory final : public IClassFactory
{
public:
    JamesDspClassFactory()
    {
        InterlockedIncrement(&g_activeObjects);
        EnsureTraceProvider();
        TraceLoggingWrite(g_jamesDspApoTraceProvider, "ClassFactoryConstructed");
    }

    ~JamesDspClassFactory()
    {
        EnsureTraceProvider();
        TraceLoggingWrite(g_jamesDspApoTraceProvider, "ClassFactoryDestroyed");
        InterlockedDecrement(&g_activeObjects);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr)
        {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid != IID_IUnknown && riid != IID_IClassFactory)
        {
            return E_NOINTERFACE;
        }
        *object = static_cast<IClassFactory*>(this);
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

    HRESULT STDMETHODCALLTYPE CreateInstance(
        IUnknown* outer,
        REFIID riid,
        void** object) override
    {
        if (outer != nullptr)
        {
            return CLASS_E_NOAGGREGATION;
        }
        if (object == nullptr)
        {
            return E_POINTER;
        }

        *object = nullptr;
        JamesDspApo* instance = new (std::nothrow) JamesDspApo();
        if (instance == nullptr)
        {
            EnsureTraceProvider();
            TraceLoggingWrite(
                g_jamesDspApoTraceProvider,
                "CreateInstance",
                TraceLoggingHexUInt32(static_cast<UINT32>(E_OUTOFMEMORY), "hr"));
            return E_OUTOFMEMORY;
        }

        const HRESULT result = instance->QueryInterface(riid, object);
        instance->Release();
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "CreateInstance",
            TraceLoggingHexUInt32(static_cast<UINT32>(result), "hr"),
            TraceLoggingGuid(riid, "riid"));
        return result;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override
    {
        if (lock)
        {
            InterlockedIncrement(&g_serverLocks);
        }
        else
        {
            InterlockedDecrement(&g_serverLocks);
        }
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "LockServer",
            TraceLoggingBool(lock != FALSE, "locked"));
        return S_OK;
    }

private:
    volatile LONG ref_count_ = 1;
};
} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
    }
    else if (reason == DLL_PROCESS_DETACH &&
             InterlockedCompareExchange(&g_traceRegistered, FALSE, FALSE) != FALSE)
    {
        TraceLoggingUnregister(g_jamesDspApoTraceProvider);
        InterlockedExchange(&g_traceRegistered, FALSE);
    }
    return TRUE;
}

extern "C" HRESULT __stdcall DllCanUnloadNow()
{
    return g_activeObjects == 0 && g_serverLocks == 0 ? S_OK : S_FALSE;
}

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** object)
{
    if (clsid != CLSID_JamesDspApo)
    {
        EnsureTraceProvider();
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "DllGetClassObject",
            TraceLoggingHexUInt32(static_cast<UINT32>(CLASS_E_CLASSNOTAVAILABLE), "hr"));
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    if (object == nullptr)
    {
        EnsureTraceProvider();
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "DllGetClassObject",
            TraceLoggingHexUInt32(static_cast<UINT32>(E_POINTER), "hr"));
        return E_POINTER;
    }

    *object = nullptr;
    JamesDspClassFactory* factory = new (std::nothrow) JamesDspClassFactory();
    if (factory == nullptr)
    {
        EnsureTraceProvider();
        TraceLoggingWrite(
            g_jamesDspApoTraceProvider,
            "DllGetClassObject",
            TraceLoggingHexUInt32(static_cast<UINT32>(E_OUTOFMEMORY), "hr"));
        return E_OUTOFMEMORY;
    }

    const HRESULT result = factory->QueryInterface(riid, object);
    factory->Release();
    TraceLoggingWrite(
        g_jamesDspApoTraceProvider,
        "DllGetClassObject",
        TraceLoggingHexUInt32(static_cast<UINT32>(result), "hr"),
        TraceLoggingGuid(clsid, "clsid"),
        TraceLoggingGuid(riid, "riid"));
    return result;
}
