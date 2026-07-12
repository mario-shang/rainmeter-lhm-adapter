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
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <functional>
#include <future>
#include <type_traits>
#include <utility>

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

    // -- MTA worker thread -------------------------------------------------
    // Every CLR host + InvokeMember call runs on this worker, whose COM
    // apartment is MTA (CoInitializeEx succeeds on a fresh thread). Rainmeter's
    // plugin/calling thread is STA: CoInitializeEx(MULTITHREADED) there returns
    // RPC_E_CHANGED_MODE and the thread stays STA, and running the CLR/LHM on it
    // corrupts process state and crashes Rainmeter (Phase 3B APPCRASH
    // 0xc0000005 in kernel32's INI/profile API, downstream of the STA run).
    // Dispatching everything to a dedicated MTA thread reproduces the
    // standalone test_plugin (MTA), which runs the same path without crashing.
    // Each public call blocks the caller until the worker finishes its task.
    std::thread worker;
    std::mutex qmtx;
    std::condition_variable qcv;
    std::queue<std::function<void()>> tasks;
    bool stop = false;
    bool comInit = false;
    bool workerStopped = false;

    Impl() { VariantInit(&target); }
    ~Impl() { VariantClear(&target); }

    // Invoke an instance method taking string args on the bridge object.
    // MUST be called on the MTA worker thread (where the COM interface pointers
    // were obtained), never on Rainmeter's STA thread.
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

    void startWorker() {
        if (worker.joinable()) return;  // already running
        worker = std::thread([this] { workerLoop(); });
    }

    void workerLoop() {
        // Fresh thread => MTA init succeeds (unlike Rainmeter's STA thread).
        comInit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(qmtx);
                qcv.wait(lk, [this] { return stop || !tasks.empty(); });
                if (stop && tasks.empty()) break;
                task = std::move(tasks.front());
                tasks.pop();
            }
            task();
        }
        if (comInit) CoUninitialize();
    }

    // Run fn on the MTA worker and block the caller until it finishes. Any C++
    // exception is swallowed and a default-constructed value is returned, so a
    // CLR/LHM failure never propagates back to (and crashes) Rainmeter's thread.
    template <typename F>
    auto runOnWorker(F&& fn) -> decltype(fn()) {
        using R = decltype(fn());
        if (workerStopped) {
            if constexpr (std::is_void_v<R>) return;
            else return R{};
        }
        auto prom = std::make_shared<std::promise<R>>();
        auto fut = prom->get_future();
        {
            std::lock_guard<std::mutex> lk(qmtx);
            tasks.emplace([prom, fn = std::forward<F>(fn)]() mutable {
                try {
                    if constexpr (std::is_void_v<R>) { fn(); prom->set_value(); }
                    else { prom->set_value(fn()); }
                } catch (...) {
                    try {
                        if constexpr (std::is_void_v<R>) { prom->set_value(); }
                        else { R def{}; prom->set_value(std::move(def)); }
                    } catch (...) {}
                }
            });
        }
        qcv.notify_one();
        return fut.get();
    }

    // CLR host + LhmBridge load + Computer.Open(). Runs on the MTA worker.
    bool initOnWorker();
};

// -- CLR hosting (runs on the MTA worker) ----------------------------------
bool LhmLibClient::Impl::initOnWorker() {
    // CoInitializeEx(MULTITHREADED) already done by workerLoop().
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
    hr = handle->Unwrap(&target);
    if (FAILED(hr)) return false;

    IUnknown* pUnk = nullptr;
    if (target.vt == VT_UNKNOWN) {
        pUnk = target.punkVal;
    } else if (target.vt == VT_DISPATCH) {
        pUnk = reinterpret_cast<IUnknown*>(target.pdispVal);
    }
    if (!pUnk) return false;

    hr = pUnk->QueryInterface(__uuidof(mrl::_Object),
                              reinterpret_cast<void**>(&bridge));
    if (FAILED(hr) || !bridge) return false;

    hr = bridge->GetType(&type);
    if (FAILED(hr) || !type) return false;

    // Keep the runtime/appdomain alive for the lifetime of the client.
    this->host = host;
    this->appDomain = appDomain;

    // Configure MUST run before Initialize: Initialize references the
    // Computer type, so JIT-compiling it resolves LibreHardwareMonitorLib via
    // the bridge's AssemblyResolve handler -- which needs the LHM directory
    // recorded by Configure first.
    {
        std::wstring cfgArg[1] = { lhmPath };
        VARIANT cfgRet;
        VariantInit(&cfgRet);
        HRESULT cfgHr = Invoke(L"Configure", cfgArg, 1, &cfgRet);
        VariantClear(&cfgRet);
        if (FAILED(cfgHr)) return false;
    }

    // Open the LHM Computer.
    {
        VARIANT ret;
        VariantInit(&ret);
        hr = Invoke(L"Initialize", nullptr, 0, &ret);
        bool ok = SUCCEEDED(hr) &&
                  (ret.vt == VT_BOOL && ret.boolVal != VARIANT_FALSE);
        VariantClear(&ret);
        available = ok;
        return ok;
    }
}

// -- Public API (each dispatches to the MTA worker) --------------------------

LhmLibClient::LhmLibClient() : m_impl(new Impl()) {}
LhmLibClient::~LhmLibClient() { Shutdown(); delete m_impl; }

bool LhmLibClient::Initialize() {
    if (!m_impl) return false;
    if (m_impl->initialized) return m_impl->available;
    m_impl->initialized = true;
    m_impl->startWorker();
    return m_impl->runOnWorker([this] { return m_impl->initOnWorker(); });
}

double LhmLibClient::QuerySensorValue(
    const std::wstring& hardwareType,
    const std::wstring& hardwareName,
    const std::wstring& sensorType,
    const std::wstring& sensorName) {
    if (!m_impl || !m_impl->available) return 0.0;
    // Capture args by reference: the calling thread blocks until the worker
    // finishes, so they outlive the task.
    return m_impl->runOnWorker([this, &hardwareType, &hardwareName,
                                &sensorType, &sensorName] {
        std::wstring args[4] = { hardwareType, hardwareName, sensorType, sensorName };
        VARIANT ret;
        VariantInit(&ret);
        HRESULT hr = m_impl->Invoke(L"GetValue", args, 4, &ret);
        double result = 0.0;
        if (SUCCEEDED(hr)) result = VariantToDouble(ret);
        VariantClear(&ret);
        return result;
    });
}

std::wstring LhmLibClient::ListSensors() {
    std::wstring result;
    if (!m_impl || !m_impl->available) return result;
    return m_impl->runOnWorker([this] {
        VARIANT ret;
        VariantInit(&ret);
        HRESULT hr = m_impl->Invoke(L"ListSensors", nullptr, 0, &ret);
        std::wstring r;
        if (SUCCEEDED(hr) && ret.vt == VT_BSTR && ret.bstrVal) {
            r.assign(ret.bstrVal);
        }
        VariantClear(&ret);
        return r;
    });
}

void LhmLibClient::Update() {
    if (!m_impl || !m_impl->available) return;
    m_impl->runOnWorker([this] {
        VARIANT ret;
        VariantInit(&ret);
        m_impl->Invoke(L"Update", nullptr, 0, &ret);
        VariantClear(&ret);
    });
}

bool LhmLibClient::IsAvailable() const {
    return m_impl && m_impl->available;
}

void LhmLibClient::Shutdown() {
    if (!m_impl) return;
    if (m_impl->workerStopped) return;
    if (!m_impl->worker.joinable()) { m_impl->workerStopped = true; return; }
    // Run managed shutdown + release every CLR COM object on the MTA worker
    // (the thread that created them), then retire the worker.
    m_impl->runOnWorker([this] {
        if (m_impl->available) {
            VARIANT ret;
            VariantInit(&ret);
            m_impl->Invoke(L"Shutdown", nullptr, 0, &ret);
            VariantClear(&ret);
            m_impl->available = false;
        }
        m_impl->type = nullptr;
        m_impl->bridge = nullptr;
        m_impl->appDomain = nullptr;
        m_impl->host = nullptr;
        VariantClear(&m_impl->target);
        VariantInit(&m_impl->target);
    });
    {
        std::lock_guard<std::mutex> lk(m_impl->qmtx);
        m_impl->stop = true;
    }
    m_impl->qcv.notify_one();
    if (m_impl->worker.joinable()) m_impl->worker.join();
    m_impl->workerStopped = true;
}
