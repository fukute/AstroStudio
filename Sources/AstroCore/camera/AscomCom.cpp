// The ASCOM camera drivers of Windows (COM, by their ProgIDs in ASCOM's registry). The driver is made and used on one thread
// (ThreadedCamera), a single-threaded apartment with its messages read: many drivers are .NET classes with timers and windows.
#include "camera/Ascom.hpp"
#include "camera/Camera.hpp"
#include "i18n/I18n.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#endif

namespace astro {
namespace cam {
namespace {

std::string utf8(const wchar_t* s, int n = -1) {
    if (!s) return "";
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, s, n, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, n, out.data(), int(out.size()), nullptr, nullptr);
    if (n < 0 && !out.empty()) out.pop_back();  // (the terminator)
    return out;
}

std::wstring wide(const std::string& s) {
    std::wstring out(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
    return out;
}

std::string systemText(HRESULT hr) {
    wchar_t* t = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(hr), 0,
                                   reinterpret_cast<wchar_t*>(&t), 0, nullptr);
    std::string s = n ? utf8(t, int(n)) : "";
    if (t) LocalFree(t);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    char code[24];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    return s.empty() ? code : s + " (" + code + ")";
}

void pumpMessages() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

struct Variant : VARIANT {
    Variant() { VariantInit(this); }
    Variant(const Variant&) = delete;
    Variant& operator=(const Variant&) = delete;
    ~Variant() { VariantClear(this); }
    void take(const Json& j) {
        VariantClear(this);
        if (j.type() == Json::Type::Bool) {
            vt = VT_BOOL;
            boolVal = j.asBool() ? VARIANT_TRUE : VARIANT_FALSE;
        } else if (j.type() == Json::Type::Number) {
            vt = VT_R8;  // (the driver's side converts it to its short / int / double)
            dblVal = j.asNumber();
        } else {
            vt = VT_BSTR;
            bstrVal = SysAllocString(wide(j.toText()).c_str());
        }
    }
};

// the thread's apartment
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

class ComObject {
public:
    ~ComObject() {
        if (d_) d_->Release();
    }
    bool create(const std::string& progId, std::string& error) {
        CLSID clsid;
        HRESULT hr = CLSIDFromProgID(wide(progId).c_str(), &clsid);
        if (SUCCEEDED(hr))
            hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER, IID_IDispatch, reinterpret_cast<void**>(&d_));
        if (SUCCEEDED(hr) && d_) return true;
        error = hr == REGDB_E_CLASSNOTREG
                    ? tr("この ASCOM ドライバーは 32 bit 専用か、正しく入っていません。64 bit 対応の版を入れるか、ASCOM Remote（Alpaca）を通して使ってください: ") + progId
                    : tr("ASCOM ドライバーを起動できません: ") + progId + "  " + systemText(hr);
        return false;
    }
    void attach(IDispatch* d) {
        d_ = d;
        if (d_) d_->AddRef();
    }
    bool invoke(const std::string& name, WORD kind, std::vector<VARIANT>& reversed, VARIANT* result, std::string& error) {
        auto it = ids_.find(name);
        if (it == ids_.end()) {
            std::wstring w = wide(name);
            LPOLESTR p = w.data();
            DISPID id = 0;
            const HRESULT hr = d_->GetIDsOfNames(IID_NULL, &p, 1, LOCALE_USER_DEFAULT, &id);
            if (FAILED(hr)) {
                error = "ASCOM: " + name + ": " + systemText(hr);
                return false;
            }
            it = ids_.emplace(name, id).first;
        }
        DISPPARAMS a{};
        DISPID put = DISPID_PROPERTYPUT;
        a.cArgs = UINT(reversed.size());
        a.rgvarg = reversed.empty() ? nullptr : reversed.data();
        if (kind == DISPATCH_PROPERTYPUT) {
            a.cNamedArgs = 1;
            a.rgdispidNamedArgs = &put;
        }
        EXCEPINFO x{};
        const HRESULT hr = d_->Invoke(it->second, IID_NULL, LOCALE_USER_DEFAULT, kind, &a, result, &x, nullptr);
        if (hr == DISP_E_EXCEPTION) {
            if (x.pfnDeferredFillIn) x.pfnDeferredFillIn(&x);
            error = x.bstrDescription && *x.bstrDescription ? utf8(x.bstrDescription) : "ASCOM: " + name + ": " + systemText(x.scode);
        } else if (FAILED(hr)) {
            error = "ASCOM: " + name + ": " + systemText(hr);
        }
        SysFreeString(x.bstrDescription);
        SysFreeString(x.bstrSource);
        SysFreeString(x.bstrHelpFile);
        return SUCCEEDED(hr);
    }

private:
    IDispatch* d_ = nullptr;
    std::map<std::string, DISPID> ids_;
};

bool toJson(VARIANT& v, Json& out);

// a list of names: an array (SAFEARRAY) or a collection (ArrayList: Count, Item)
bool listToJson(VARIANT& v, Json& out) {
    out = Json::array();
    if (v.vt & VT_ARRAY) {
        SAFEARRAY* a = v.vt & VT_BYREF ? *v.pparray : v.parray;
        VARTYPE t = VT_EMPTY;
        LONG lo = 0, hi = -1;
        if (!a || SafeArrayGetDim(a) != 1 || FAILED(SafeArrayGetVartype(a, &t)) || FAILED(SafeArrayGetLBound(a, 1, &lo)) || FAILED(SafeArrayGetUBound(a, 1, &hi)))
            return false;
        for (LONG i = lo; i <= hi; ++i) {
            Variant e;
            Json j;
            if (t == VT_VARIANT) {
                if (FAILED(SafeArrayGetElement(a, &i, static_cast<VARIANT*>(&e)))) return false;
            } else if (t == VT_BSTR) {
                if (FAILED(SafeArrayGetElement(a, &i, &e.bstrVal))) return false;
                e.vt = VT_BSTR;
            } else {
                return false;
            }
            if (!toJson(e, j)) return false;
            out.push(j);
        }
        return true;
    }
    IDispatch* d = v.vt == VT_DISPATCH ? v.pdispVal : nullptr;
    if (!d && v.vt == VT_UNKNOWN && v.punkVal) {
        if (FAILED(v.punkVal->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&d)))) return false;
    } else if (d) {
        d->AddRef();
    }
    if (!d) return false;
    ComObject o;
    o.attach(d);
    d->Release();
    std::string e;
    std::vector<VARIANT> none;
    Variant count;
    if (!o.invoke("Count", DISPATCH_PROPERTYGET, none, &count, e) || FAILED(VariantChangeType(&count, &count, 0, VT_I4))) return false;
    for (LONG i = 0; i < count.lVal && i < 1000; ++i) {
        VARIANT k;
        VariantInit(&k);
        k.vt = VT_I4;
        k.lVal = i;
        std::vector<VARIANT> args = {k};
        Variant item;
        Json j;
        if (!o.invoke("Item", DISPATCH_PROPERTYGET | DISPATCH_METHOD, args, &item, e) || !toJson(item, j)) return false;
        out.push(j);
    }
    return true;
}

bool toJson(VARIANT& v, Json& out) {
    switch (v.vt) {
        case VT_BOOL: out = Json::boolean(v.boolVal != VARIANT_FALSE); return true;
        case VT_BSTR: out = Json::string(utf8(v.bstrVal, v.bstrVal ? int(SysStringLen(v.bstrVal)) : -1)); return true;
        case VT_EMPTY:
        case VT_NULL: return false;
        default: break;
    }
    if ((v.vt & VT_ARRAY) || v.vt == VT_DISPATCH || v.vt == VT_UNKNOWN) return listToJson(v, out);
    Variant n;
    if (FAILED(VariantChangeType(&n, &v, 0, VT_R8))) return false;
    out = Json::number(n.dblVal);
    return true;
}

bool toArray(VARIANT& v, AscomArray& out) {
    if (!(v.vt & VT_ARRAY)) return false;
    SAFEARRAY* a = v.vt & VT_BYREF ? *v.pparray : v.parray;
    VARTYPE t = VT_EMPTY;
    if (!a || FAILED(SafeArrayGetVartype(a, &t))) return false;
    const UINT rank = SafeArrayGetDim(a);
    if (rank != 2 && rank != 3) return false;
    LONG n[3] = {0, 0, 1};
    for (UINT i = 0; i < rank; ++i) {
        LONG lo = 0, hi = -1;
        if (FAILED(SafeArrayGetLBound(a, i + 1, &lo)) || FAILED(SafeArrayGetUBound(a, i + 1, &hi)) || hi < lo) return false;
        n[i] = hi - lo + 1;
    }
    out.width = int(n[0]);
    out.height = int(n[1]);
    out.planes = int(n[2]);
    // [x, y, plane] of a SAFEARRAY: the first index runs fastest
    out.stepX = 1;
    out.stepY = size_t(n[0]);
    out.stepPlane = size_t(n[0]) * size_t(n[1]);
    const size_t count = size_t(n[0]) * size_t(n[1]) * size_t(n[2]);
    void* data = nullptr;
    if (FAILED(SafeArrayAccessData(a, &data))) return false;
    size_t size = 0;
    switch (t) {
        case VT_I2: out.type = AscomArray::Int16; size = 2; break;
        case VT_UI2: out.type = AscomArray::UInt16; size = 2; break;
        case VT_I4:
        case VT_INT: out.type = AscomArray::Int32; size = 4; break;
        case VT_UI4:
        case VT_UINT: out.type = AscomArray::UInt32; size = 4; break;
        case VT_R4: out.type = AscomArray::Single; size = 4; break;
        case VT_R8: out.type = AscomArray::Double; size = 8; break;
        case VT_UI1: out.type = AscomArray::Byte; size = 1; break;
        case VT_VARIANT: {  // (drivers for scripts)
            out.type = AscomArray::Double;
            out.bytes.resize(count * 8);
            const VARIANT* s = static_cast<const VARIANT*>(data);
            for (size_t i = 0; i < count; ++i) {
                Variant x;
                const double d = SUCCEEDED(VariantChangeType(&x, const_cast<VARIANT*>(s + i), 0, VT_R8)) ? x.dblVal : 0;
                std::memcpy(out.bytes.data() + i * 8, &d, 8);
            }
            SafeArrayUnaccessData(a);
            return true;
        }
        default: break;
    }
    if (size) {
        const auto* s = static_cast<const unsigned char*>(data);
        out.bytes.assign(s, s + count * size);
    }
    SafeArrayUnaccessData(a);
    return size > 0;
}

class ComLink : public AscomLink {
public:
    bool create(const std::string& progId, std::string& error) { return o_.create(progId, error); }
    bool get(const std::string& property, Json& value, std::string& error) override {
        std::vector<VARIANT> none;
        Variant v;
        if (!o_.invoke(property, DISPATCH_PROPERTYGET, none, &v, error)) return false;
        if (toJson(v, value)) return true;
        error = "ASCOM: " + property;
        return false;
    }
    bool put(const std::string& property, const Json& value, std::string& error) override {
        Variant v;
        v.take(value);
        std::vector<VARIANT> args = {v};  // (v keeps what it holds)
        return o_.invoke(property, DISPATCH_PROPERTYPUT, args, nullptr, error);
    }
    bool call(const std::string& method, const Arguments& arguments, std::string& error) override {
        std::vector<Variant> held(arguments.size());
        std::vector<VARIANT> args(arguments.size());
        for (size_t i = 0; i < arguments.size(); ++i) {
            held[i].take(arguments[i].second);
            args[arguments.size() - 1 - i] = held[i];  // (the last argument first)
        }
        Variant result;
        return o_.invoke(method, DISPATCH_METHOD, args, &result, error);
    }
    bool image(AscomArray& out, std::string& error) override {
        std::vector<VARIANT> none;
        Variant v;
        if (!o_.invoke("ImageArray", DISPATCH_PROPERTYGET, none, &v, error)) return false;
        if (toArray(v, out)) return true;
        error = tr("カメラの画像の形式がわかりません");
        return false;
    }
    void idle() override { pumpMessages(); }

private:
    ComObject o_;
};

// the device with its thread's apartment (which goes last)
class ComDevice : public Device {
public:
    explicit ComDevice(std::string progId) : progId_(std::move(progId)) {}
    bool open(CameraInfo& info, std::string& error) override {
        auto link = std::unique_ptr<ComLink>(new ComLink);
        if (!link->create(progId_, error)) return false;
        d_ = ascomDevice(std::move(link));
        return d_->open(info, error);
    }
    std::vector<Control> controls() override { return d_->controls(); }
    bool set(const std::string& id, double v, std::string& e) override { return d_->set(id, v, e); }
    bool expose(double s, bool dark, Exposure& x, Image& out, std::string& e) override { return d_->expose(s, dark, x, out, e); }
    void idle() override { pumpMessages(); }

private:
    Apartment apartment_;
    std::string progId_;
    std::unique_ptr<Device> d_;
};

const char kPrefix[] = "ascom:";

class AscomDriver : public Driver {
public:
    std::string name() const override { return "ASCOM"; }
    bool available(std::string&) override { return !registered().empty(); }  // (no ASCOM: no news)
    std::vector<CameraInfo> list(std::string&) override { return registered(); }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        for (const CameraInfo& c : registered())
            if (c.id == id) {
                const std::string progId = id.substr(sizeof kPrefix - 1);
                return openThreaded(c, [progId] { return std::unique_ptr<Device>(new ComDevice(progId)); }, error);
            }
        error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
        return nullptr;
    }
    bool setup(const std::string& id, std::string& error) override {
        bool ok = false;
        onOwnThread([&] {
            Apartment a;
            ComLink link;
            ok = link.create(id.substr(sizeof kPrefix - 1), error) && link.call("SetupDialog", {}, error);
        });
        return ok;
    }

private:
    // ASCOM's list of drivers (installed ones, whether their camera is there or not): the 32 bit part of the registry
    static std::vector<CameraInfo> registered() {
        std::vector<CameraInfo> out;
        for (const REGSAM view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASCOM\\Camera Drivers", 0, KEY_READ | view, &key) != ERROR_SUCCESS) continue;
            wchar_t name[256];
            for (DWORD i = 0;; ++i) {
                DWORD n = 256;
                if (RegEnumKeyExW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                CameraInfo c;
                const std::string progId = utf8(name, int(n));
                c.id = kPrefix + progId;
                c.driver = "ASCOM";
                wchar_t title[512] = {0};
                DWORD size = sizeof title - sizeof(wchar_t);
                if (RegGetValueW(key, name, nullptr, RRF_RT_REG_SZ, nullptr, title, &size) == ERROR_SUCCESS && title[0]) c.name = utf8(title);
                else c.name = progId;
                bool known = false;
                for (const CameraInfo& o : out) known |= o.id == c.id;
                if (!known) out.push_back(c);
            }
            RegCloseKey(key);
        }
        return out;
    }
};

}  // namespace

namespace detail {
Driver* ascomDriver() {
    static AscomDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro

#else

namespace astro {
namespace cam {
namespace detail {
Driver* ascomDriver() {
    class None : public Driver {
        std::string name() const override { return "ASCOM"; }
        bool available(std::string&) override { return false; }
        std::vector<CameraInfo> list(std::string&) override { return {}; }
        std::unique_ptr<Camera> open(const std::string&, std::string&) override { return nullptr; }
    };
    static None d;
    return &d;
}
}  // namespace detail
}  // namespace cam
}  // namespace astro

#endif
