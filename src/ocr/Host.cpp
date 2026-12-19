#include "Ocr.h"
#include <wrl/client.h>
#include <bit>
#include <cstring>
#include <string_view>

// Use the .NET Framework type libraries that ship alongside csc.exe on Windows.
#pragma warning(push)
#pragma warning(disable:4192) // IStream and friends are already defined by Windows.
#import "mscoree.tlb" raw_interfaces_only no_smart_pointers
#import "mscorlib.tlb" raw_interfaces_only no_smart_pointers rename("ReportEvent", "ClrReportEvent") rename("or", "ClrOr")
#pragma warning(pop)

namespace snap {
namespace {
using Microsoft::WRL::ComPtr;

// Only the dedicated panel and recognition processes need the CLR. Load the
// Windows system shim here so normal capture also works without .NET or OCR.
int runEmbedded() {
#ifdef SNAP_TEST_OCR_OVERRIDE
    wchar_t fail[8]{};
    if (GetEnvironmentVariableW(L"SNAPLITE_TEST_OCR_CLR_FAIL", fail, 8)) return 3;
#endif
    auto resource = FindResourceW(nullptr, L"LIGHTSNAP_OCR", RT_RCDATA);
    if (!resource) return 1;
    const auto size = SizeofResource(nullptr, resource);
    const auto bytes = LockResource(LoadResource(nullptr, resource));
    if (!size || !bytes) return 1;

    auto shim = LoadLibraryExW(L"mscoree.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shim) return 3;
    using Bind = HRESULT(WINAPI*)(LPCWSTR, LPCWSTR, DWORD, REFCLSID, REFIID, void**);
    auto bind = std::bit_cast<Bind>(GetProcAddress(shim, "CorBindToRuntimeEx"));
    ComPtr<mscoree::ICorRuntimeHost> runtime;
    if (!bind || FAILED(bind(L"v4.0.30319", L"wks", 0, __uuidof(mscoree::CorRuntimeHost),
                             IID_PPV_ARGS(&runtime))) || FAILED(runtime->Start())) return 3;
    ComPtr<IUnknown> unknown;
    ComPtr<mscorlib::_AppDomain> domain;
    if (FAILED(runtime->GetDefaultDomain(&unknown)) || FAILED(unknown.As(&domain))) return 1;

    // AppDomain.Load(byte[]) and a parameterless Main keep the entire managed
    // assembly in memory. No extracted files or search paths are required.
    auto image = SafeArrayCreateVector(VT_UI1, 0, size);
    if (!image) return 1;
    std::memcpy(image->pvData, bytes, size);
    ComPtr<mscorlib::_Assembly> assembly;
    const auto loaded = domain->Load_3(image, &assembly);
    SafeArrayDestroy(image);
    ComPtr<mscorlib::_MethodInfo> entry;
    if (FAILED(loaded) || FAILED(assembly->get_EntryPoint(&entry)) || !entry) return 1;
    VARIANT result{};
    const auto invoked = entry->Invoke_3(VARIANT{}, nullptr, &result);
    const int code = SUCCEEDED(invoked) && result.vt == VT_I4 ? result.lVal : 1;
    VariantClear(&result);
    return code;
}
}

std::optional<int> runOcrCommand(int argc, wchar_t* const* argv) {
    if (!argv || argc < 2) return std::nullopt;
    const std::wstring_view command = argv[1];
    if (command == L"--panel") return argc == 4 ? runEmbedded() : 2;
    if (command == L"--windows" || command == L"--windows-2x")
        return argc == 2 ? runEmbedded() : 2;
    return std::nullopt;
}
}
