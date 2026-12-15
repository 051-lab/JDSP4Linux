#include <windows.h>

#include <initguid.h>
#include <audioclient.h>
#include <audioengineextensionapo.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <fstream>
#include <filesystem>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "JamesDspApoIds.h"

using Microsoft::WRL::ComPtr;

namespace
{
constexpr wchar_t kFxEndpointEffectClsidValue[] =
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7";
constexpr wchar_t kCompositeFxEndpointEffectClsidValue[] =
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15";
constexpr std::array<const wchar_t*, 17> kAssociationValueNames{
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},0",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6",
    kFxEndpointEffectClsidValue,
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},11",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},12",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},13",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14",
    kCompositeFxEndpointEffectClsidValue,
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},19",
    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},20",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},5",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},6",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},7",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},11",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},12",
    L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},13"};

std::string ToUtf8(const std::wstring& source)
{
    if (source.empty())
    {
        return {};
    }

    const int bytes = WideCharToMultiByte(
        CP_UTF8, 0, source.data(), static_cast<int>(source.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
    {
        return {};
    }

    std::string result(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, source.data(), static_cast<int>(source.size()), result.data(), bytes, nullptr, nullptr);
    return result;
}

std::string JsonEscape(const std::string& source)
{
    std::ostringstream output;
    for (const unsigned char character : source)
    {
        switch (character)
        {
        case '"':
            output << "\\\"";
            break;
        case '\\':
            output << "\\\\";
            break;
        case '\b':
            output << "\\b";
            break;
        case '\f':
            output << "\\f";
            break;
        case '\n':
            output << "\\n";
            break;
        case '\r':
            output << "\\r";
            break;
        case '\t':
            output << "\\t";
            break;
        default:
            if (character < 0x20)
            {
                constexpr char digits[] = "0123456789abcdef";
                output << "\\u00" << digits[character >> 4] << digits[character & 0x0f];
            }
            else
            {
                output << character;
            }
        }
    }
    return output.str();
}

std::wstring ReadProperty(IPropertyStore* store, REFPROPERTYKEY key)
{
    if (store == nullptr)
    {
        return {};
    }

    PROPVARIANT value;
    PropVariantInit(&value);
    const HRESULT result = store->GetValue(key, &value);
    if (FAILED(result) || value.vt == VT_EMPTY)
    {
        PropVariantClear(&value);
        return {};
    }

    PWSTR rendered = nullptr;
    std::wstring text;
    if (SUCCEEDED(PropVariantToStringAlloc(value, &rendered)) && rendered != nullptr)
    {
        text = rendered;
        CoTaskMemFree(rendered);
    }
    PropVariantClear(&value);
    return text;
}

bool ContainsJamesDspClsid(const std::wstring& value)
{
    CLSID parsed{};
    return !value.empty() && SUCCEEDED(CLSIDFromString(value.c_str(), &parsed)) &&
        parsed == CLSID_JamesDspApo;
}

const char* DeviceStateName(DWORD state)
{
    switch (state)
    {
    case DEVICE_STATE_ACTIVE:
        return "active";
    case DEVICE_STATE_DISABLED:
        return "disabled";
    case DEVICE_STATE_NOTPRESENT:
        return "notPresent";
    case DEVICE_STATE_UNPLUGGED:
        return "unplugged";
    default:
        return "unknown";
    }
}

struct StereoFormatProbe
{
    std::string result = "unavailable";
    UINT32 sample_rate = 0;
};

StereoFormatProbe ProbeStereoFloat32(IMMDevice* device)
{
    StereoFormatProbe probe;
    ComPtr<IAudioClient> client;
    HRESULT result = device->Activate(
        __uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
        reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(result))
    {
        return probe;
    }

    WAVEFORMATEX* mix_format = nullptr;
    result = client->GetMixFormat(&mix_format);
    if (FAILED(result) || mix_format == nullptr)
    {
        return probe;
    }

    probe.sample_rate = mix_format->nSamplesPerSec;
    WAVEFORMATEXTENSIBLE requested{};
    requested.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    requested.Format.nChannels = 2;
    requested.Format.nSamplesPerSec = probe.sample_rate;
    requested.Format.wBitsPerSample = 32;
    requested.Format.nBlockAlign = requested.Format.nChannels * sizeof(FLOAT32);
    requested.Format.nAvgBytesPerSec = requested.Format.nSamplesPerSec * requested.Format.nBlockAlign;
    requested.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    requested.Samples.wValidBitsPerSample = 32;
    requested.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    requested.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    WAVEFORMATEX* closest_match = nullptr;
    result = client->IsFormatSupported(
        AUDCLNT_SHAREMODE_SHARED, &requested.Format, &closest_match);
    if (result == S_OK)
    {
        probe.result = "supported";
    }
    else if (result == S_FALSE)
    {
        probe.result = "closestMatchOnly";
    }
    else
    {
        probe.result = "unsupported";
    }

    CoTaskMemFree(closest_match);
    CoTaskMemFree(mix_format);
    return probe;
}

void WriteJsonString(std::ostream& output, const char* key, const std::wstring& value, bool comma = true)
{
    output << "      \"" << key << "\": \"" << JsonEscape(ToUtf8(value)) << "\"";
    if (comma)
    {
        output << ",";
    }
    output << "\n";
}

void WriteRegistryBytes(std::ostream& output, const BYTE* data, DWORD size)
{
    const std::ios_base::fmtflags flags = output.flags();
    const char fill = output.fill();
    output << std::hex << std::setfill('0');
    for (DWORD index = 0; index < size; ++index)
    {
        output << std::setw(2) << static_cast<unsigned int>(data[index]);
    }
    output.flags(flags);
    output.fill(fill);
}

void WriteRegistryKeyEntries(
    std::ostream& output, HKEY key, const std::wstring& relative_path, bool& first_key)
{
    DWORD subkey_count = 0;
    DWORD maximum_subkey_name = 0;
    DWORD value_count = 0;
    DWORD maximum_value_name = 0;
    DWORD maximum_value_data = 0;
    if (RegQueryInfoKeyW(
            key, nullptr, nullptr, nullptr, &subkey_count, &maximum_subkey_name, nullptr,
            &value_count, &maximum_value_name, &maximum_value_data, nullptr, nullptr) != ERROR_SUCCESS)
    {
        return;
    }

    if (!first_key)
    {
        output << ",\n";
    }
    first_key = false;
    output << "          {\"path\": \"" << JsonEscape(ToUtf8(relative_path)) << "\", \"values\": [";
    bool first_value = true;
    std::vector<wchar_t> value_name(static_cast<size_t>(maximum_value_name) + 2);
    std::vector<BYTE> value_data(static_cast<size_t>(maximum_value_data) + 1);
    for (DWORD value_index = 0; value_index < value_count; ++value_index)
    {
        DWORD name_size = maximum_value_name + 1;
        DWORD data_size = maximum_value_data;
        DWORD type = 0;
        if (RegEnumValueW(
                key, value_index, value_name.data(), &name_size, nullptr, &type,
                value_data.data(), &data_size) != ERROR_SUCCESS)
        {
            continue;
        }
        if (!first_value)
        {
            output << ", ";
        }
        first_value = false;
        output << "{\"name\": \"" << JsonEscape(ToUtf8(std::wstring(value_name.data(), name_size)))
               << "\", \"type\": " << type << ", \"dataHex\": \"";
        WriteRegistryBytes(output, value_data.data(), data_size);
        output << "\"}";
    }
    output << "]}";

    std::vector<wchar_t> subkey_name(static_cast<size_t>(maximum_subkey_name) + 2);
    for (DWORD subkey_index = 0; subkey_index < subkey_count; ++subkey_index)
    {
        DWORD name_size = maximum_subkey_name + 1;
        if (RegEnumKeyExW(
                key, subkey_index, subkey_name.data(), &name_size, nullptr, nullptr, nullptr, nullptr) !=
            ERROR_SUCCESS)
        {
            continue;
        }

        HKEY child = nullptr;
        if (RegOpenKeyExW(key, subkey_name.data(), 0, KEY_READ | KEY_WOW64_64KEY, &child) != ERROR_SUCCESS)
        {
            continue;
        }
        const std::wstring child_path = relative_path.empty()
            ? std::wstring(subkey_name.data(), name_size)
            : relative_path + L"\\" + std::wstring(subkey_name.data(), name_size);
        WriteRegistryKeyEntries(output, child, child_path, first_key);
        RegCloseKey(child);
    }
}

std::wstring RegistryFxPath(const std::wstring& endpoint_id)
{
    const size_t endpoint_component = endpoint_id.find(L".{");
    if (endpoint_component == std::wstring::npos)
    {
        return {};
    }

    return L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" +
        endpoint_id.substr(endpoint_component + 1) + L"\\FxProperties";
}

HKEY OpenRegistryFxSnapshot(const std::wstring& endpoint_id)
{
    const std::wstring path = RegistryFxPath(endpoint_id);
    if (path.empty())
    {
        return nullptr;
    }

    HKEY fx_properties = nullptr;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &fx_properties) != ERROR_SUCCESS)
    {
        return nullptr;
    }
    return fx_properties;
}

void WriteRegistryFxSnapshot(std::ostream& output, const std::wstring& endpoint_id)
{
    const std::wstring path = RegistryFxPath(endpoint_id);
    HKEY fx_properties = OpenRegistryFxSnapshot(endpoint_id);
    if (fx_properties == nullptr)
    {
        output << "      \"fxRegistrySnapshot\": {\"available\": false, \"keys\": []},\n";
        return;
    }

    output << "      \"fxRegistrySnapshot\": {\"available\": true, \"registryPath\": \""
           << JsonEscape(ToUtf8(path)) << "\", \"keys\": [\n";
    bool first_key = true;
    WriteRegistryKeyEntries(output, fx_properties, L"", first_key);
    output << "\n        ]},\n";
    RegCloseKey(fx_properties);
}

struct RegistryValue
{
    bool exists = false;
    DWORD type = REG_NONE;
    std::vector<BYTE> data;
};

RegistryValue ReadRegistryValue(HKEY key, const wchar_t* name)
{
    RegistryValue value;
    DWORD data_size = 0;
    const LONG query_result =
        RegQueryValueExW(key, name, nullptr, &value.type, nullptr, &data_size);
    if (query_result != ERROR_SUCCESS)
    {
        return value;
    }

    value.data.resize(data_size);
    if (RegQueryValueExW(key, name, nullptr, &value.type, value.data.data(), &data_size) != ERROR_SUCCESS)
    {
        value.data.clear();
        return value;
    }
    value.data.resize(data_size);
    value.exists = true;
    return value;
}

std::vector<std::wstring> ReadMultiString(const RegistryValue& value)
{
    std::vector<std::wstring> entries;
    if (!value.exists || value.type != REG_MULTI_SZ ||
        value.data.size() < sizeof(wchar_t) * 2 ||
        value.data.size() % sizeof(wchar_t) != 0)
    {
        return entries;
    }

    const wchar_t* cursor = reinterpret_cast<const wchar_t*>(value.data.data());
    const wchar_t* const end =
        reinterpret_cast<const wchar_t*>(value.data.data() + value.data.size());
    while (cursor < end && *cursor != L'\0')
    {
        const wchar_t* terminator = cursor;
        while (terminator < end && *terminator != L'\0')
        {
            ++terminator;
        }
        if (terminator == end)
        {
            entries.clear();
            return entries;
        }
        entries.emplace_back(cursor, terminator);
        cursor = terminator + 1;
    }
    return entries;
}

void HashBytes(uint64_t& hash, const BYTE* bytes, size_t size)
{
    constexpr uint64_t kFNVPrime = 1099511628211ULL;
    for (size_t index = 0; index < size; ++index)
    {
        hash ^= bytes[index];
        hash *= kFNVPrime;
    }
}

void HashWideString(uint64_t& hash, const std::wstring& value)
{
    HashBytes(hash, reinterpret_cast<const BYTE*>(value.data()), value.size() * sizeof(wchar_t));
    constexpr BYTE separator[] = {0xff, 0x00, 0xff, 0x00};
    HashBytes(hash, separator, sizeof(separator));
}

struct RegistryEntry
{
    std::wstring name;
    DWORD type = REG_NONE;
    std::vector<BYTE> data;
};

void HashRegistryTree(HKEY key, const std::wstring& relative_path, uint64_t& hash)
{
    HashWideString(hash, relative_path);

    DWORD subkey_count = 0;
    DWORD maximum_subkey_name = 0;
    DWORD value_count = 0;
    DWORD maximum_value_name = 0;
    DWORD maximum_value_data = 0;
    if (RegQueryInfoKeyW(
            key, nullptr, nullptr, nullptr, &subkey_count, &maximum_subkey_name, nullptr,
            &value_count, &maximum_value_name, &maximum_value_data, nullptr, nullptr) != ERROR_SUCCESS)
    {
        return;
    }

    std::vector<RegistryEntry> values;
    std::vector<wchar_t> value_name(static_cast<size_t>(maximum_value_name) + 2);
    std::vector<BYTE> value_data(static_cast<size_t>(maximum_value_data) + 1);
    for (DWORD index = 0; index < value_count; ++index)
    {
        DWORD name_size = maximum_value_name + 1;
        DWORD data_size = maximum_value_data;
        RegistryEntry entry;
        if (RegEnumValueW(
                key, index, value_name.data(), &name_size, nullptr, &entry.type,
                value_data.data(), &data_size) != ERROR_SUCCESS)
        {
            continue;
        }
        entry.name.assign(value_name.data(), name_size);
        entry.data.assign(value_data.begin(), value_data.begin() + data_size);
        values.push_back(std::move(entry));
    }
    std::sort(values.begin(), values.end(), [](const RegistryEntry& left, const RegistryEntry& right) {
        return left.name < right.name;
    });
    for (const RegistryEntry& value : values)
    {
        HashWideString(hash, value.name);
        HashBytes(hash, reinterpret_cast<const BYTE*>(&value.type), sizeof(value.type));
        HashBytes(hash, value.data.data(), value.data.size());
    }

    std::vector<std::wstring> subkeys;
    std::vector<wchar_t> subkey_name(static_cast<size_t>(maximum_subkey_name) + 2);
    for (DWORD index = 0; index < subkey_count; ++index)
    {
        DWORD name_size = maximum_subkey_name + 1;
        if (RegEnumKeyExW(
                key, index, subkey_name.data(), &name_size, nullptr, nullptr, nullptr, nullptr) ==
            ERROR_SUCCESS)
        {
            subkeys.emplace_back(subkey_name.data(), name_size);
        }
    }
    std::sort(subkeys.begin(), subkeys.end());
    for (const std::wstring& subkey : subkeys)
    {
        HKEY child = nullptr;
        if (RegOpenKeyExW(key, subkey.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &child) == ERROR_SUCCESS)
        {
            const std::wstring child_path =
                relative_path.empty() ? subkey : relative_path + L"\\" + subkey;
            HashRegistryTree(child, child_path, hash);
            RegCloseKey(child);
        }
    }
}

std::string RegistryFxFingerprint(const std::wstring& endpoint_id)
{
    HKEY fx_properties = OpenRegistryFxSnapshot(endpoint_id);
    if (fx_properties == nullptr)
    {
        return {};
    }

    uint64_t hash = 14695981039346656037ULL;
    HashRegistryTree(fx_properties, L"", hash);
    RegCloseKey(fx_properties);
    std::ostringstream output;
    output << std::hex << std::setfill('0') << std::setw(16) << hash;
    return output.str();
}

std::string RegistryAssociationFingerprint(const std::wstring& endpoint_id)
{
    HKEY fx_properties = OpenRegistryFxSnapshot(endpoint_id);
    if (fx_properties == nullptr)
    {
        return {};
    }

    uint64_t hash = 14695981039346656037ULL;
    HashWideString(hash, L"documented-association-values-v1");
    for (const wchar_t* name : kAssociationValueNames)
    {
        HashWideString(hash, name);
        const RegistryValue value = ReadRegistryValue(fx_properties, name);
        const BYTE exists = value.exists ? 1 : 0;
        HashBytes(hash, &exists, sizeof(exists));
        if (value.exists)
        {
            HashBytes(hash, reinterpret_cast<const BYTE*>(&value.type), sizeof(value.type));
            HashBytes(hash, value.data.data(), value.data.size());
        }
    }
    RegCloseKey(fx_properties);
    std::ostringstream output;
    output << std::hex << std::setfill('0') << std::setw(16) << hash;
    return output.str();
}

std::wstring JamesDspClsidText()
{
    wchar_t value[64]{};
    StringFromGUID2(CLSID_JamesDspApo, value, static_cast<int>(std::size(value)));
    return value;
}

bool ContainsCaseInsensitive(const std::vector<std::wstring>& entries, const std::wstring& wanted)
{
    return std::any_of(entries.begin(), entries.end(), [&wanted](const std::wstring& entry) {
        return _wcsicmp(entry.c_str(), wanted.c_str()) == 0;
    });
}

HRESULT InspectEndpoints(std::ostream& output)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator.GetAddressOf()));
    if (FAILED(result))
    {
        return result;
    }

    ComPtr<IMMDeviceCollection> devices;
    result = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATEMASK_ALL, devices.GetAddressOf());
    if (FAILED(result))
    {
        return result;
    }

    UINT count = 0;
    result = devices->GetCount(&count);
    if (FAILED(result))
    {
        return result;
    }

    output << "{\n"
              "  \"schemaVersion\": 1,\n"
              "  \"readOnly\": true,\n"
              "  \"registrationMutationEnabled\": false,\n"
              "  \"endpoints\": [\n";
    bool first_endpoint = true;
    for (UINT index = 0; index < count; ++index)
    {
        ComPtr<IMMDevice> device;
        if (FAILED(devices->Item(index, device.GetAddressOf())))
        {
            continue;
        }

        LPWSTR endpoint_id = nullptr;
        DWORD state = 0;
        ComPtr<IPropertyStore> properties;
        if (FAILED(device->GetId(&endpoint_id)) ||
            FAILED(device->GetState(&state)) ||
            FAILED(device->OpenPropertyStore(STGM_READ, properties.GetAddressOf())))
        {
            CoTaskMemFree(endpoint_id);
            continue;
        }

        const std::wstring friendly_name = ReadProperty(properties.Get(), PKEY_Device_FriendlyName);
        const std::wstring association = ReadProperty(properties.Get(), PKEY_FX_Association);
        const std::wstring stream_clsid = ReadProperty(properties.Get(), PKEY_FX_StreamEffectClsid);
        const std::wstring mode_clsid = ReadProperty(properties.Get(), PKEY_FX_ModeEffectClsid);
        const std::wstring endpoint_clsid = ReadProperty(properties.Get(), PKEY_FX_EndpointEffectClsid);
        const std::wstring modes =
            ReadProperty(properties.Get(), PKEY_EFX_ProcessingModes_Supported_For_Streaming);
        const StereoFormatProbe stereo_probe = ProbeStereoFloat32(device.Get());

        if (!first_endpoint)
        {
            output << ",\n";
        }
        first_endpoint = false;
        output << "    {\n";
        WriteJsonString(output, "id", endpoint_id == nullptr ? L"" : endpoint_id);
        WriteJsonString(output, "displayName", friendly_name);
        output << "      \"state\": \"" << DeviceStateName(state) << "\",\n"
               << "      \"stereoFloat32SharedMode\": \"" << stereo_probe.result << "\",\n"
               << "      \"stereoProbeSampleRate\": " << stereo_probe.sample_rate << ",\n";
        WriteJsonString(output, "fxAssociation", association);
        WriteJsonString(output, "streamEffectClsid", stream_clsid);
        WriteJsonString(output, "modeEffectClsid", mode_clsid);
        WriteJsonString(output, "endpointEffectClsid", endpoint_clsid);
        WriteJsonString(output, "endpointProcessingModes", modes);
        WriteRegistryFxSnapshot(output, endpoint_id == nullptr ? L"" : endpoint_id);
        output << "      \"jamesDspEndpointEffectVisibleViaPropertyStore\": "
               << (ContainsJamesDspClsid(endpoint_clsid) ? "true" : "false") << "\n"
               << "    }";
        CoTaskMemFree(endpoint_id);
    }
    output << "\n  ]\n}\n";
    return S_OK;
}

HRESULT WriteAttachmentPlan(
    const std::wstring& endpoint_id, const std::filesystem::path& apo_dll, std::ostream& output)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator.GetAddressOf()));
    if (FAILED(result))
    {
        return result;
    }

    ComPtr<IMMDevice> device;
    result = enumerator->GetDevice(endpoint_id.c_str(), device.GetAddressOf());
    if (FAILED(result))
    {
        return result;
    }

    DWORD state = 0;
    ComPtr<IPropertyStore> properties;
    if (FAILED(device->GetState(&state)) ||
        FAILED(device->OpenPropertyStore(STGM_READ, properties.GetAddressOf())))
    {
        return E_FAIL;
    }
    const std::wstring friendly_name = ReadProperty(properties.Get(), PKEY_Device_FriendlyName);
    const StereoFormatProbe format_probe = ProbeStereoFloat32(device.Get());
    const std::string backup_tree_fingerprint = RegistryFxFingerprint(endpoint_id);
    const std::string association_fingerprint = RegistryAssociationFingerprint(endpoint_id);
    HKEY fx_properties = OpenRegistryFxSnapshot(endpoint_id);
    const RegistryValue single_efx =
        fx_properties == nullptr ? RegistryValue{} : ReadRegistryValue(fx_properties, kFxEndpointEffectClsidValue);
    const RegistryValue composite_efx =
        fx_properties == nullptr ? RegistryValue{} : ReadRegistryValue(fx_properties, kCompositeFxEndpointEffectClsidValue);
    const std::vector<std::wstring> composite_entries = ReadMultiString(composite_efx);
    if (fx_properties != nullptr)
    {
        RegCloseKey(fx_properties);
    }

    const bool dll_exists = std::filesystem::is_regular_file(apo_dll);
    const bool active_stereo =
        state == DEVICE_STATE_ACTIVE && format_probe.result == "supported";
    const bool composite_is_multi_string = composite_efx.exists && composite_efx.type == REG_MULTI_SZ;
    const bool composite_can_be_extended = !composite_efx.exists || composite_is_multi_string;
    const bool already_composite =
        ContainsCaseInsensitive(composite_entries, JamesDspClsidText());
    const bool would_replace_single = single_efx.exists && !composite_efx.exists;
    const bool candidate_for_experiment =
        dll_exists && active_stereo && !backup_tree_fingerprint.empty() &&
        !association_fingerprint.empty() && composite_can_be_extended &&
        !would_replace_single && !already_composite;
    const char* strategy = already_composite
        ? "alreadyListedInCompositeEndpointEffects"
        : would_replace_single
            ? "blockedWouldReplaceExistingSingleEndpointEffect"
            : composite_efx.exists
                ? "appendToCompositeEndpointEffects"
                : "createCompositeEndpointEffectsList";

    output << "{\n"
              "  \"schemaVersion\": 1,\n"
              "  \"manifestType\": \"jamesdspExperimentalAttachmentDryRun\",\n"
              "  \"readOnly\": true,\n"
              "  \"writeCapableToolEnabled\": false,\n"
              "  \"supportedDeploymentModel\": \"driverAssociatedComponentizedAPO\",\n"
              "  \"endpointRegistryAttachmentStatus\": \"experimentalUnsupportedUntilValidated\",\n"
              "  \"endpoint\": {\n";
    WriteJsonString(output, "id", endpoint_id);
    WriteJsonString(output, "displayName", friendly_name);
    output << "      \"state\": \"" << DeviceStateName(state) << "\",\n"
           << "      \"stereoFloat32SharedMode\": \"" << format_probe.result << "\",\n"
           << "      \"stereoProbeSampleRate\": " << format_probe.sample_rate << ",\n"
           << "      \"fxBackupTreeFingerprint\": \"" << backup_tree_fingerprint << "\",\n"
           << "      \"associationPreconditionFingerprint\": \"" << association_fingerprint << "\",\n";
    WriteRegistryFxSnapshot(output, endpoint_id);
    output << "      \"backupRequiredBeforeAnyMutation\": true\n"
              "    },\n"
              "  \"apo\": {\n"
           << "    \"clsid\": \"" << JsonEscape(ToUtf8(JamesDspClsidText())) << "\",\n"
           << "    \"dllPath\": \"" << JsonEscape(ToUtf8(apo_dll.wstring())) << "\",\n"
           << "    \"dllExists\": " << (dll_exists ? "true" : "false") << "\n"
              "  },\n"
              "  \"assessment\": {\n"
           << "    \"strategy\": \"" << strategy << "\",\n"
           << "    \"singleEndpointEffectValueExists\": " << (single_efx.exists ? "true" : "false") << ",\n"
           << "    \"compositeEndpointEffectValueExists\": " << (composite_efx.exists ? "true" : "false") << ",\n"
           << "    \"compositeEndpointEffectValueIsMultiString\": " << (composite_is_multi_string ? "true" : "false") << ",\n"
           << "    \"compositeEndpointEffectValueCanBeExtended\": " << (composite_can_be_extended ? "true" : "false") << ",\n"
           << "    \"jamesDspAlreadyInCompositeList\": " << (already_composite ? "true" : "false") << ",\n"
           << "    \"candidateForExperimentalValidation\": " << (candidate_for_experiment ? "true" : "false") << ",\n"
              "    \"readyToApply\": false\n"
              "  },\n"
              "  \"prospectiveCompositeEndpointEffectList\": [";
    bool first_entry = true;
    for (const std::wstring& entry : composite_entries)
    {
        if (!first_entry)
        {
            output << ", ";
        }
        first_entry = false;
        output << "\"" << JsonEscape(ToUtf8(entry)) << "\"";
    }
    if (!already_composite && !would_replace_single)
    {
        if (!first_entry)
        {
            output << ", ";
        }
        output << "\"" << JsonEscape(ToUtf8(JamesDspClsidText())) << "\"";
    }
    output << "],\n"
              "  \"requiredBeforeWriteImplementation\": [\n"
              "    \"Prove a compatible APO registration/deployment mechanism for this endpoint.\",\n"
              "    \"Verify this exact FX snapshot fingerprint immediately before any mutation.\",\n"
              "    \"Implement byte-exact restoration of the full FxProperties subtree.\",\n"
              "    \"Validate processing-mode registration and audio-service restart behavior on a recoverable endpoint.\"\n"
              "  ]\n"
              "}\n";
    return S_OK;
}

int VerifyCurrentFingerprint(
    const std::wstring& endpoint_id, const std::string& expected, bool association_only)
{
    const std::string current = association_only
        ? RegistryAssociationFingerprint(endpoint_id)
        : RegistryFxFingerprint(endpoint_id);
    if (current.empty())
    {
        std::cerr << "FAIL no readable FxProperties snapshot exists for endpoint\n";
        return 1;
    }
    if (current != expected)
    {
        std::cerr << "FAIL endpoint FX state changed expected=" << expected
                  << " current=" << current << "\n";
        return 1;
    }
    std::cout << "PASS endpoint "
              << (association_only ? "association precondition" : "FX backup tree")
              << " fingerprint=" << current << "\n";
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const bool inspect_to_stdout = argc == 1;
    const bool inspect_to_file = argc == 3 && std::wstring(argv[1]) == L"--output";
    const bool attachment_plan =
        argc == 6 && std::wstring(argv[1]) == L"--plan-attachment" &&
        std::wstring(argv[4]) == L"--output";
    const bool verify_fingerprint =
        argc == 4 && std::wstring(argv[1]) == L"--verify-current";
    const bool verify_association =
        argc == 4 && std::wstring(argv[1]) == L"--verify-association-current";
    if (!inspect_to_stdout && !inspect_to_file && !attachment_plan && !verify_fingerprint &&
        !verify_association)
    {
        std::wcerr << L"usage:\n"
                      L"  jamesdsp_endpoint_inspector [--output <snapshot.json>]\n"
                      L"  jamesdsp_endpoint_inspector --plan-attachment <endpoint-id> <apo-dll> --output <plan.json>\n"
                      L"  jamesdsp_endpoint_inspector --verify-current <endpoint-id> <backup-tree-fingerprint>\n"
                      L"  jamesdsp_endpoint_inspector --verify-association-current <endpoint-id> <association-fingerprint>\n";
        return 2;
    }

    const HRESULT initialize_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialize_result))
    {
        std::cerr << "FAIL COM initialization hr=0x" << std::hex << initialize_result << "\n";
        return 1;
    }

    if (verify_fingerprint || verify_association)
    {
        const int result = VerifyCurrentFingerprint(argv[2], ToUtf8(argv[3]), verify_association);
        CoUninitialize();
        return result;
    }

    std::ostringstream result_json;
    const HRESULT result = attachment_plan
        ? WriteAttachmentPlan(argv[2], std::filesystem::path(argv[3]), result_json)
        : InspectEndpoints(result_json);
    CoUninitialize();
    if (FAILED(result))
    {
        std::cerr << "FAIL endpoint inspection hr=0x" << std::hex << result << "\n";
        return 1;
    }

    if (inspect_to_file || attachment_plan)
    {
        const std::filesystem::path output_path = attachment_plan
            ? std::filesystem::path(argv[5])
            : std::filesystem::path(argv[2]);
        std::ofstream output_file(output_path, std::ios::out | std::ios::trunc);
        if (!output_file)
        {
            std::wcerr << L"FAIL unable to open JSON output " << output_path.c_str() << L"\n";
            return 2;
        }
        output_file << result_json.str();
    }
    else
    {
        std::cout << result_json.str();
    }
    return 0;
}
