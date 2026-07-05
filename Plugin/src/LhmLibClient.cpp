// LhmLibClient -- native CLR host that drives LibreHardwareMonitorLib.dll
// through the managed LhmBridge assembly.
//
// See LhmLibClient.h for the design overview. Everything .NET-related is
// kept inside this translation unit (PIMPL) so the rest of the plugin does
// not depend on the CLR type libraries.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>

#include <string>
#include <vector>

#include "LhmLibClient.h"

// The CLR hosting interfaces (ICorRuntimeHost + CorRuntimeHost coclass).
// #import reads the type library at compile time, producing correct vtables
// and GUIDs; no mscoree.lib / metahost.h is required (neither ships with the
// minimal VS Build Tools installed here).
#import "C:\Windows\Microsoft.NET\Framework64\v4.0.30319\mscoree.tlb" \
    raw_interfaces_only rename_namespace("mse")
// The managed reflection surface (_AppDomain, _Type, _Object, BindingFlags).
#import "C:\Windows\Microsoft.NET\Framework64\v4.0.30319\mscorlib.tlb" \
    raw_interfaces_only rename_namespace("mrl")

namespace {

// BindingFlags.Public(0x10) | Instance(0x4) | InvokeMethod(0x100)
const mrl::BindingFlags kInvokeInstance = (mrl::BindingFlags)0x114;

typedef HRESULT(__stdcall *PFN_CorBindToRuntimeEx)(
    const wchar_t*, const wchar_t*, unsigned long,
    const IID&, const IID&, void**);

// RAII wrapper for a BSTR allocated with SysAllocString*.
class LocalBstr {
public:
    LocalBstr(const wchar_t* s) : b_(SysAllocString(s)) {}
    LocalBstr(const wchar_t* s, UINT len) : b_(SysAllocStringLen(s, len)) {}
    ~LocalBstr() { if (b_) SysFreeString(b_); }
    BSTR get() const { return b_; }
    LocalBstr(const LocalBstr&) = delete;
    LocalBstr& operator=(const LocalBstr&) = delete;
private:
    BSTR b_;
};

// Build a one-dimensional SAFEARRAY of VARIANT(VT_BSTR) from the given
// wide strings. Returns a new array (caller destroys it) or nullptr.
SAFEARRAY* MakeStringArgs(const std::wstring* vals, size_t n) {
    if (n == 0) {
        SAFEARRAYBOUND bnd;
        bnd.lLbound = 0;
        bnd.cElements = 0;
        return SafeArrayCreate(VT_VARIANT, 1, &bnd);
    }
    SAFEARRAYBOUND bnd;
    bnd.lLbound = 0;
    bnd.cElements = n;
    SAFEARRAY* psa = SafeArrayCreate(VT_VARIANT, 1, &bnd);
    if (!psa) return nullptr;
    for (LONG i = 0; i < static_cast<LONG>(n); ++i) {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocStringLen(vals[i].c_str(),
                                       static_cast<UINT>(vals[i].size()));
        HRESULT hr = SafeArrayPutElement(psa, &i, &v);
        VariantClear(&v);  // SafeArrayPutElement copied the VARIANT.
        if (FAILED(hr)) {
            SafeArrayDestroy(psa);
            return nullptr;
        }
    }
    return psa;
}

// Read a VARIANT returned by InvokeMember as a double.
double VariantToDouble(const VARIANT& v) {
    switch (v.vt) {
        case VT_R8: return v.dblVal;
        case VT_R4: return static_cast<double>(v.fltVal);
        case VT_I4: return static_cast<double>(v.lVal);
        case VT_I2: return static_cast<double>(v.iVal);
        case VT_INT: return static_cast<double>(v.intVal);
        case VT_BOOL: return (v.boolVal != VARIANT_FALSE) ? 1.0 : 0.0;
        default: return 0.0;
    }
}

// Directory containing this plugin DLL. Used to locate LhmBridge.dll, which
// is installed alongside HWiNFO.dll.
std::wstring GetPluginDir() {
    HMODULE hMod = nullptr;
    // Any function address in this translation unit identifies our module.
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&GetPluginDir), &hMod)) {
        return L"";
    }
    wchar_t buf[MAX_PATH] = {0};
    DWORD len = GetModuleFileNameW(hMod, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"";
    std::wstring path(buf, len);
    size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? L"" : path.substr(0, slash);
}

std::wstring JoinPath(const std::wstring& dir, const wchar_t* file) {
    if (dir.empty()) return file;
    std::wstring p = dir;
    if (p.back() != L'\\' && p.back() != L'/') p += L'\\';
    p += file;
    return p;
}

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES &&
            !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

// Locate LibreHardwareMonitorLib.dll. Resolution order:
//   1. %LHM_LIB_PATH% environment variable (full path to the dll)
//   2. Default install directory C:\Program Files\LibreHardwareMonitor
//   3. 32-bit fallback C:\Program Files (x86)\LibreHardwareMonitor
std::wstring FindLhmLibPath() {
    wchar_t envBuf[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"LHM_LIB_PATH", envBuf, MAX_PATH);
    if (n > 0 && n < MAX_PATH && FileExists(envBuf)) {
        return envBuf;
    }
    const wchar_t* candidates[] = {
        L"C:\\Program Files\\LibreHardwareMonitor\\LibreHardwareMonitorLib.dll",
        L"C:\\Program Files (x86)\\LibreHardwareMonitor\\LibreHardwareMonitorLib.dll",
    };
    for (const wchar_t* c : candidates) {
        if (FileExists(c)) return c;
    }
    return L"";
}

std::wstring FindBridgePath() {
    std::wstring dir = GetPluginDir();
    if (dir.empty()) return L"";
    std::wstring path = JoinPath(dir, L"LhmBridge.dll");
    return FileExists(path) ? path : L"";
}

}  // namespace

struct LhmLibClient::Impl {
    mse::ICorRuntimeHostPtr host;
    mrl::_AppDomainPtr appDomain;
    mrl::_ObjectPtr bridge;
    mrl::_TypePtr type;
    VARIANT target;
    bool available = false;
    bool initialized = false;

    Impl() { VariantInit(&target); }
    ~Impl() { VariantClear(&target); }

    // Invoke an instance method taking string arguments on the bridge object.
    HRESULT Invoke(const wchar_t* name,
                   const std::wstring* args, size_t nArgs,
                   VARIANT* ret) {
        if (!type) return E_NOTIMPL;
        LocalBstr bName(name);
        SAFEARRAY* psa = MakeStringArgs(args, nArgs);
        if (!psa && nArgs > 0) return E_OUTOFMEMORY;
        HRESULT hr = type->InvokeMember_3(
            bName.get(), kInvokeInstance, nullptr, target, psa, ret);
        if (psa) SafeArrayDestroy(psa);
        return hr;
    }
};

LhmLibClient::LhmLibClient() : m_impl(new Impl()) {}
LhmLibClient::~LhmLibClient() { Shutdown(); delete m_impl; }

bool LhmLibClient::Initialize() {
    if (!m_impl) return false;
    if (m_impl->initialized) return m_impl->available;
    m_impl->initialized = true;

    // COM may already be initialized by Rainmeter; tolerate a mode mismatch.
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    (void)hrCom;

    std::wstring bridgePath = FindBridgePath();
    std::wstring lhmPath = FindLhmLibPath();
    if (bridgePath.empty()) return false;
    if (lhmPath.empty()) return false;

    HMODULE hMscoree = LoadLibraryW(L"mscoree.dll");
    if (!hMscoree) return false;
    auto pfnCorBind = reinterpret_cast<PFN_CorBindToRuntimeEx>(
        GetProcAddress(hMscoree, "CorBindToRuntimeEx"));
    if (!pfnCorBind) return false;

    mse::ICorRuntimeHostPtr host;
    HRESULT hr = pfnCorBind(L"v4.0.30319", nullptr, 0,
                            __uuidof(mse::CorRuntimeHost),
                            __uuidof(mse::ICorRuntimeHost),
                            reinterpret_cast<void**>(&host));
    if (FAILED(hr) || !host) return false;
    hr = host->Start();
    if (FAILED(hr)) return false;

    IUnknown* pAppUnk = nullptr;
    hr = host->GetDefaultDomain(&pAppUnk);
    if (FAILED(hr) || !pAppUnk) return false;
    mrl::_AppDomainPtr appDomain;
    hr = pAppUnk->QueryInterface(__uuidof(mrl::_AppDomain),
                                 reinterpret_cast<void**>(&appDomain));
    pAppUnk->Release();
    if (FAILED(hr) || !appDomain) return false;

    // Load LhmBridge.dll and construct LhmAdapter.Bridge.
    mrl::_ObjectHandlePtr handle;
    {
        LocalBstr bAsm(bridgePath.c_str());
        LocalBstr bType(L"LhmAdapter.Bridge");
        hr = appDomain->CreateInstanceFrom(bAsm.get(), bType.get(), &handle);
    }
    if (FAILED(hr) || !handle) return false;

    // Unwrap yields the managed object as a VARIANT (CCW).
    hr = handle->Unwrap(&m_impl->target);
    if (FAILED(hr)) return false;

    IUnknown* pUnk = nullptr;
    if (m_impl->target.vt == VT_UNKNOWN) {
        pUnk = m_impl->target.punkVal;
    } else if (m_impl->target.vt == VT_DISPATCH) {
        pUnk = reinterpret_cast<IUnknown*>(m_impl->target.pdispVal);
    }
    if (!pUnk) return false;

    hr = pUnk->QueryInterface(__uuidof(mrl::_Object),
                              reinterpret_cast<void**>(&m_impl->bridge));
    if (FAILED(hr) || !m_impl->bridge) return false;

    hr = m_impl->bridge->GetType(&m_impl->type);
    if (FAILED(hr) || !m_impl->type) return false;

    // Keep the runtime/appdomain alive for the lifetime of the client.
    m_impl->host = host;
    m_impl->appDomain = appDomain;

    // Configure MUST run before Initialize: Initialize references the
    // Computer type, so JIT-compiling it resolves LibreHardwareMonitorLib via
    // the bridge's AssemblyResolve handler -- which needs the LHM directory
    // recorded by Configure first.
    {
        std::wstring cfgArg[1] = { lhmPath };
        VARIANT cfgRet;
        VariantInit(&cfgRet);
        HRESULT cfgHr = m_impl->Invoke(L"Configure", cfgArg, 1, &cfgRet);
        VariantClear(&cfgRet);
        if (FAILED(cfgHr)) return false;
    }

    // Open the LHM Computer.
    {
        VARIANT ret;
        VariantInit(&ret);
        hr = m_impl->Invoke(L"Initialize", nullptr, 0, &ret);
        bool ok = SUCCEEDED(hr) &&
                  (ret.vt == VT_BOOL && ret.boolVal != VARIANT_FALSE);
        VariantClear(&ret);
        m_impl->available = ok;
        return ok;
    }
}

double LhmLibClient::QuerySensorValue(
    const std::wstring& hardwareType,
    const std::wstring& hardwareName,
    const std::wstring& sensorType,
    const std::wstring& sensorName) {
    if (!m_impl || !m_impl->available) return 0.0;

    std::wstring args[4] = { hardwareType, hardwareName, sensorType, sensorName };
    VARIANT ret;
    VariantInit(&ret);
    HRESULT hr = m_impl->Invoke(L"GetValue", args, 4, &ret);
    double result = 0.0;
    if (SUCCEEDED(hr)) {
        result = VariantToDouble(ret);
    }
    VariantClear(&ret);
    return result;
}

bool LhmLibClient::IsAvailable() const {
    return m_impl && m_impl->available;
}

void LhmLibClient::Shutdown() {
    if (!m_impl) return;
    if (m_impl->available) {
        VARIANT ret;
        VariantInit(&ret);
        m_impl->Invoke(L"Shutdown", nullptr, 0, &ret);
        VariantClear(&ret);
    }
    m_impl->available = false;
    m_impl->type = nullptr;
    m_impl->bridge = nullptr;
    m_impl->appDomain = nullptr;
    m_impl->host = nullptr;
    VariantClear(&m_impl->target);
    VariantInit(&m_impl->target);
}