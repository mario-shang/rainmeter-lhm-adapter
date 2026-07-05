#include "LhmWmiClient.h"
#include <sstream>
#include <algorithm>
#include <comdef.h>

#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

// ============================================================================
// Construction / Destruction
// ============================================================================

LhmWmiClient::LhmWmiClient() = default;

LhmWmiClient::~LhmWmiClient() {
    Shutdown();
}

// ============================================================================
// Initialize / Shutdown
// ============================================================================

bool LhmWmiClient::Initialize() {
    if (m_initialized) {
        return m_connected;
    }

    HRESULT hr;

    // Initialize COM for this thread (multi-threaded apartment)
    hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return false;
    }

    // Initialize COM security (required for WMI on local machine)
    hr = CoInitializeSecurity(
        nullptr,
        -1,
        nullptr,
        nullptr,
        RPC_C_AUTHN_LEVEL_DEFAULT,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE,
        nullptr
    );
    if (FAILED(hr) && hr != RPC_E_TOO_LATE) {
        CoUninitialize();
        return false;
    }

    // Create WMI locator
    hr = CoCreateInstance(
        CLSID_WbemLocator,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWbemLocator,
        reinterpret_cast<void**>(&m_locator)
    );
    if (FAILED(hr)) {
        CoUninitialize();
        return false;
    }

    // Connect to the LHM WMI namespace
    _bstr_t namespacePath(L"root\\LibreHardwareMonitor");
    hr = m_locator->ConnectServer(
        namespacePath,
        nullptr,
        nullptr,
        nullptr,
        0,
        nullptr,
        nullptr,
        &m_services
    );
    if (FAILED(hr)) {
        // Fall back to root\OpenHardwareMonitor for older LHM versions
        namespacePath = L"root\\OpenHardwareMonitor";
        hr = m_locator->ConnectServer(
            namespacePath,
            nullptr,
            nullptr,
            nullptr,
            0,
            nullptr,
            nullptr,
            &m_services
        );
    }
    if (FAILED(hr)) {
        m_locator->Release();
        m_locator = nullptr;
        CoUninitialize();
        return false;
    }

    // Set security on the proxy
    hr = CoSetProxyBlanket(
        m_services,
        RPC_C_AUTHN_WINNT,
        RPC_C_AUTHZ_NONE,
        nullptr,
        RPC_C_AUTHN_LEVEL_CALL,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE
    );
    if (FAILED(hr)) {
        m_services->Release();
        m_services = nullptr;
        m_locator->Release();
        m_locator = nullptr;
        CoUninitialize();
        return false;
    }

    m_initialized = true;
    m_connected = true;

    // Build the hardware lookup map
    BuildHardwareMap();

    return true;
}

void LhmWmiClient::Shutdown() {
    if (m_services) {
        m_services->Release();
        m_services = nullptr;
    }
    if (m_locator) {
        m_locator->Release();
        m_locator = nullptr;
    }
    if (m_initialized) {
        CoUninitialize();
        m_initialized = false;
    }
    m_connected = false;
    m_hardwareMap.clear();
}

// ============================================================================
// Hardware Map
// ============================================================================

void LhmWmiClient::BuildHardwareMap() {
    m_hardwareMap.clear();

    if (!m_connected) {
        return;
    }

    IEnumWbemClassObject* enumerator = ExecuteQuery(L"SELECT * FROM Hardware");
    if (!enumerator) {
        return;
    }

    while (true) {
        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        HRESULT hr = enumerator->Next(WBEM_INFINITE, 1, &obj, &returned);
        if (FAILED(hr) || returned == 0) {
            break;
        }

        // Get the full WMI path (used as key for Parent lookups)
        std::wstring hwPath = GetStringProperty(obj, L"__PATH");
        std::wstring hwType = GetStringProperty(obj, L"HardwareType");
        std::wstring hwName = GetStringProperty(obj, L"Name");

        if (!hwPath.empty()) {
            m_hardwareMap[hwPath] = std::make_pair(hwType, hwName);
        }

        obj->Release();
    }

    enumerator->Release();
}

void LhmWmiClient::RefreshHardwareMap() {
    BuildHardwareMap();
}

bool LhmWmiClient::LookupHardware(const std::wstring& parentPath,
                                  std::wstring& hwType,
                                  std::wstring& hwName) {
    auto it = m_hardwareMap.find(parentPath);
    if (it != m_hardwareMap.end()) {
        hwType = it->second.first;
        hwName = it->second.second;
        return true;
    }
    // If exact match fails, try case-insensitive lookup
    for (const auto& pair : m_hardwareMap) {
        if (_wcsicmp(pair.first.c_str(), parentPath.c_str()) == 0) {
            hwType = pair.second.first;
            hwName = pair.second.second;
            return true;
        }
    }
    return false;
}

// ============================================================================
// WQL Helpers
// ============================================================================

std::wstring LhmWmiClient::WqlEscape(const std::wstring& input) {
    // Escape backslashes and double quotes for WQL string literals
    std::wstring result;
    result.reserve(input.size() + 4);
    for (wchar_t ch : input) {
        if (ch == L'\\' || ch == L'"') {
            result += L'\\';
        }
        result += ch;
    }
    return result;
}

IEnumWbemClassObject* LhmWmiClient::ExecuteQuery(const std::wstring& query) {
    if (!m_services) {
        return nullptr;
    }

    IEnumWbemClassObject* enumerator = nullptr;
    HRESULT hr = m_services->ExecQuery(
        _bstr_t(L"WQL"),
        _bstr_t(query.c_str()),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr,
        &enumerator
    );

    if (FAILED(hr)) {
        return nullptr;
    }

    return enumerator;
}

std::wstring LhmWmiClient::GetStringProperty(IWbemClassObject* obj, const wchar_t* name) {
    if (!obj) return L"";

    VARIANT vtProp;
    VariantInit(&vtProp);
    HRESULT hr = obj->Get(name, 0, &vtProp, nullptr, nullptr);
    if (FAILED(hr) || vtProp.vt != VT_BSTR) {
        VariantClear(&vtProp);
        return L"";
    }

    std::wstring result(vtProp.bstrVal, SysStringLen(vtProp.bstrVal));
    VariantClear(&vtProp);
    return result;
}

double LhmWmiClient::GetNumericProperty(IWbemClassObject* obj, const wchar_t* name) {
    if (!obj) return 0.0;

    VARIANT vtProp;
    VariantInit(&vtProp);
    HRESULT hr = obj->Get(name, 0, &vtProp, nullptr, nullptr);
    if (FAILED(hr)) {
        VariantClear(&vtProp);
        return 0.0;
    }

    double result = 0.0;
    switch (vtProp.vt) {
        case VT_R4:  result = static_cast<double>(vtProp.fltVal); break;
        case VT_R8:  result = vtProp.dblVal; break;
        case VT_I2:  result = static_cast<double>(vtProp.iVal); break;
        case VT_I4:  result = static_cast<double>(vtProp.lVal); break;
        case VT_UI2: result = static_cast<double>(vtProp.uiVal); break;
        case VT_UI4: result = static_cast<double>(vtProp.ulVal); break;
        case VT_BSTR: {
            // Some LHM versions return Value as string
            result = _wtof(vtProp.bstrVal);
            break;
        }
        default: break;
    }
    VariantClear(&vtProp);
    return result;
}

// ============================================================================
// Public API
// ============================================================================

double LhmWmiClient::QuerySensorValue(
    const std::wstring& hardwareType,
    const std::wstring& hardwareName,
    const std::wstring& sensorType,
    const std::wstring& sensorName) {

    if (!m_connected) {
        return 0.0;
    }

    // Build WQL query filtering by SensorType and SensorName
    std::wstringstream query;
    query << L"SELECT * FROM Sensor"
          << L" WHERE SensorType=\"" << WqlEscape(sensorType) << L"\""
          << L" AND Name=\"" << WqlEscape(sensorName) << L"\"";

    IEnumWbemClassObject* enumerator = ExecuteQuery(query.str());
    if (!enumerator) {
        return 0.0;
    }

    double result = 0.0;
    bool found = false;

    while (!found) {
        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        HRESULT hr = enumerator->Next(WBEM_INFINITE, 1, &obj, &returned);
        if (FAILED(hr) || returned == 0) {
            break;
        }

        // Get the Parent property and look up hardware info
        std::wstring parentPath = GetStringProperty(obj, L"Parent");
        std::wstring hwType, hwName;
        LookupHardware(parentPath, hwType, hwName);

        bool typeMatch = (hardwareType.empty() ||
                          _wcsicmp(hwType.c_str(), hardwareType.c_str()) == 0);
        bool nameMatch = (hardwareName.empty() ||
                          _wcsicmp(hwName.c_str(), hardwareName.c_str()) == 0);

        if (typeMatch && nameMatch) {
            result = GetNumericProperty(obj, L"Value");
            found = true;
        }

        obj->Release();
    }

    enumerator->Release();
    return result;
}

std::vector<LhmWmiClient::SensorInfo> LhmWmiClient::EnumerateSensors() {
    std::vector<SensorInfo> results;

    if (!m_connected) {
        return results;
    }

    // Refresh hardware map to ensure we have latest data
    if (m_hardwareMap.empty()) {
        BuildHardwareMap();
    }

    IEnumWbemClassObject* enumerator = ExecuteQuery(L"SELECT * FROM Sensor");
    if (!enumerator) {
        return results;
    }

    while (true) {
        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        HRESULT hr = enumerator->Next(WBEM_INFINITE, 1, &obj, &returned);
        if (FAILED(hr) || returned == 0) {
            break;
        }

        SensorInfo info;
        info.sensorType = GetStringProperty(obj, L"SensorType");
        info.sensorName = GetStringProperty(obj, L"Name");
        info.value = GetNumericProperty(obj, L"Value");

        // Look up hardware info from Parent property
        std::wstring parentPath = GetStringProperty(obj, L"Parent");
        LookupHardware(parentPath, info.hardwareType, info.hardwareName);

        results.push_back(std::move(info));
        obj->Release();
    }

    enumerator->Release();
    return results;
}
