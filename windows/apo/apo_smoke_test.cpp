#include <windows.h>

#include <audioengineextensionapo.h>
#include <baseaudioprocessingobject.h>
#include <ksmedia.h>
#include <objbase.h>

#include <cmath>
#include <cstdio>

#include "JamesDspApoIds.h"

using DllGetClassObjectFunction = HRESULT(__stdcall*)(REFCLSID, REFIID, void**);

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: apo_smoke_test <JamesDspApo.dll>\n");
        return 2;
    }

    HMODULE module = LoadLibraryA(argv[1]);
    if (module == nullptr)
    {
        std::fprintf(stderr, "FAIL LoadLibrary error=%lu\n", GetLastError());
        return 1;
    }

    auto get_class_object = reinterpret_cast<DllGetClassObjectFunction>(
        GetProcAddress(module, "DllGetClassObject"));
    if (get_class_object == nullptr)
    {
        std::fprintf(stderr, "FAIL DllGetClassObject export missing\n");
        FreeLibrary(module);
        return 1;
    }

    IClassFactory* factory = nullptr;
    HRESULT result = get_class_object(CLSID_JamesDspApo, IID_IClassFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL class factory hr=0x%08lx\n", static_cast<unsigned long>(result));
        FreeLibrary(module);
        return 1;
    }

    IAudioProcessingObject* processing_object = nullptr;
    result = factory->CreateInstance(
        nullptr, __uuidof(IAudioProcessingObject), reinterpret_cast<void**>(&processing_object));
    factory->Release();
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL create APO hr=0x%08lx\n", static_cast<unsigned long>(result));
        FreeLibrary(module);
        return 1;
    }

    APO_REG_PROPERTIES* properties = nullptr;
    result = processing_object->GetRegistrationProperties(&properties);
    if (FAILED(result) || properties == nullptr || properties->u32MinInputConnections != 1 ||
        properties->u32MaxOutputConnections != 1)
    {
        std::fprintf(stderr, "FAIL registration properties hr=0x%08lx\n", static_cast<unsigned long>(result));
        if (properties != nullptr)
        {
            CoTaskMemFree(properties);
        }
        processing_object->Release();
        FreeLibrary(module);
        return 1;
    }
    CoTaskMemFree(properties);

    APOInitSystemEffects2 initialization{};
    initialization.APOInit.cbSize = sizeof(initialization);
    initialization.APOInit.clsid = CLSID_JamesDspApo;
    initialization.AudioProcessingMode = AUDIO_SIGNALPROCESSINGMODE_DEFAULT;
    result = processing_object->Initialize(
        sizeof(initialization), reinterpret_cast<BYTE*>(&initialization));
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL initialize APO hr=0x%08lx\n", static_cast<unsigned long>(result));
        processing_object->Release();
        FreeLibrary(module);
        return 1;
    }

    IAudioProcessingObjectConfiguration* configuration = nullptr;
    IAudioProcessingObjectRT* realtime = nullptr;
    IAudioSystemEffects3* effects_control = nullptr;
    result = processing_object->QueryInterface(
        __uuidof(IAudioProcessingObjectConfiguration), reinterpret_cast<void**>(&configuration));
    if (SUCCEEDED(result))
    {
        result = processing_object->QueryInterface(
            __uuidof(IAudioProcessingObjectRT), reinterpret_cast<void**>(&realtime));
    }
    if (SUCCEEDED(result))
    {
        result = processing_object->QueryInterface(
            __uuidof(IAudioSystemEffects3), reinterpret_cast<void**>(&effects_control));
    }
    processing_object->Release();
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL APO interfaces hr=0x%08lx\n", static_cast<unsigned long>(result));
        if (configuration != nullptr)
        {
            configuration->Release();
        }
        if (realtime != nullptr)
        {
            realtime->Release();
        }
        FreeLibrary(module);
        return 1;
    }

    AUDIO_SYSTEMEFFECT* effects = nullptr;
    UINT effect_count = 0;
    result = effects_control->GetControllableSystemEffectsList(&effects, &effect_count, nullptr);
    if (FAILED(result) || effect_count != 1 || effects == nullptr ||
        effects[0].id != JamesDspGainEffectId || !effects[0].canSetState)
    {
        std::fprintf(stderr, "FAIL effects discovery hr=0x%08lx count=%u\n",
            static_cast<unsigned long>(result), effect_count);
        CoTaskMemFree(effects);
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }
    CoTaskMemFree(effects);

    UNCOMPRESSEDAUDIOFORMAT format{
        KSDATAFORMAT_SUBTYPE_IEEE_FLOAT,
        2,
        sizeof(FLOAT32),
        32,
        48000.0f,
        SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT};
    IAudioMediaType* media_type = nullptr;
    result = CreateAudioMediaTypeFromUncompressedAudioFormat(&format, &media_type);
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL media type hr=0x%08lx\n", static_cast<unsigned long>(result));
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }

    FLOAT32 input[8]{1.0f, -1.0f, 0.5f, -0.5f, 0.25f, -0.25f, 0.75f, -0.75f};
    FLOAT32 output[8]{};
    APO_CONNECTION_DESCRIPTOR input_descriptor{
        APO_CONNECTION_BUFFER_TYPE_EXTERNAL,
        reinterpret_cast<UINT_PTR>(input),
        4,
        media_type,
        APO_CONNECTION_DESCRIPTOR_SIGNATURE};
    APO_CONNECTION_DESCRIPTOR output_descriptor{
        APO_CONNECTION_BUFFER_TYPE_EXTERNAL,
        reinterpret_cast<UINT_PTR>(output),
        4,
        media_type,
        APO_CONNECTION_DESCRIPTOR_SIGNATURE};
    APO_CONNECTION_DESCRIPTOR* input_descriptors[]{&input_descriptor};
    APO_CONNECTION_DESCRIPTOR* output_descriptors[]{&output_descriptor};
    result = configuration->LockForProcess(1, input_descriptors, 1, output_descriptors);
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL lock for process hr=0x%08lx\n", static_cast<unsigned long>(result));
        media_type->Release();
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }

    APO_CONNECTION_PROPERTY input_property{
        reinterpret_cast<UINT_PTR>(input), 4, BUFFER_VALID, APO_CONNECTION_PROPERTY_SIGNATURE};
    APO_CONNECTION_PROPERTY output_property{
        reinterpret_cast<UINT_PTR>(output), 0, BUFFER_INVALID, APO_CONNECTION_PROPERTY_SIGNATURE};
    APO_CONNECTION_PROPERTY* input_properties[]{&input_property};
    APO_CONNECTION_PROPERTY* output_properties[]{&output_property};
    realtime->APOProcess(1, input_properties, 1, output_properties);
    if (output_property.u32BufferFlags != BUFFER_VALID ||
        std::fabs(output[0] - 0.5011872336f) > 0.000001f)
    {
        std::fprintf(stderr, "FAIL enabled process output=%f\n", output[0]);
        configuration->UnlockForProcess();
        media_type->Release();
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }

    result = effects_control->SetAudioSystemEffectState(
        JamesDspGainEffectId, AUDIO_SYSTEMEFFECT_STATE_OFF);
    if (FAILED(result))
    {
        std::fprintf(stderr, "FAIL effect bypass hr=0x%08lx\n", static_cast<unsigned long>(result));
        configuration->UnlockForProcess();
        media_type->Release();
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }

    output[0] = 0.0f;
    output_property.u32BufferFlags = BUFFER_INVALID;
    realtime->APOProcess(1, input_properties, 1, output_properties);
    if (std::fabs(output[0] - input[0]) > 0.000001f)
    {
        std::fprintf(stderr, "FAIL bypass process output=%f\n", output[0]);
        configuration->UnlockForProcess();
        media_type->Release();
        configuration->Release();
        realtime->Release();
        effects_control->Release();
        FreeLibrary(module);
        return 1;
    }

    configuration->UnlockForProcess();
    media_type->Release();
    configuration->Release();
    realtime->Release();
    effects_control->Release();
    FreeLibrary(module);
    std::printf("PASS JamesDspApo COM, stereo gain, and bypass smoke test\n");
    return 0;
}
