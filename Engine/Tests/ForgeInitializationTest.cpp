#define WIN32_LEAN_AND_MEAN
#include "Forge/LuxForgeApi.h"
#include <cstdio>
#include <cstring>
#include <d3d12.h>
#include <dxgi.h>
#include <thread>
#include <unknwn.h>
#include <unordered_map>
#include <windows.h>

namespace {
using GetProcAddressFn = FARPROC(WINAPI*)(HMODULE, LPCSTR);
GetProcAddressFn g_GetProcAddress = nullptr;
unsigned g_FailedDeviceCalls = 0;
unsigned g_FailCreationStage = 0;

std::unordered_map<uint64_t, unsigned> g_CreationStages;

HRESULT WINAPI FailCreateDevice(void* adapter, unsigned level, const GUID& iid, void** device) {
    bool fail = g_FailCreationStage == 0;
    if (g_FailCreationStage && device) {
        IDXGIAdapter* dxgi = nullptr;
        if (adapter &&
            SUCCEEDED(reinterpret_cast<IUnknown*>(adapter)->QueryInterface(IID_PPV_ARGS(&dxgi)))) {
            DXGI_ADAPTER_DESC desc{};
            const auto result = dxgi->GetDesc(&desc);
            dxgi->Release();
            if (SUCCEEDED(result)) {
                // DXGI can reuse a released adapter's address during the same enumeration.
                const auto& id = desc.AdapterLuid;
                const auto key = (static_cast<uint64_t>(id.HighPart) << 32) | id.LowPart;
                fail = ++g_CreationStages[key] == g_FailCreationStage;
            }
        }
    }
    if (!fail) {
        using CreateDeviceFn = HRESULT(WINAPI*)(void*, unsigned, const GUID&, void**);
        const auto createDevice = reinterpret_cast<CreateDeviceFn>(
            g_GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12CreateDevice"));
        return createDevice(adapter, level, iid, device);
    }
    ++g_FailedDeviceCalls;
    if (device)
        *device = nullptr;
    return static_cast<HRESULT>(0x887A0004L);
}

FARPROC WINAPI ResolveProcAddress(HMODULE module, LPCSTR name) {
    if (reinterpret_cast<ULONG_PTR>(name) > 0xffff && std::strcmp(name, "D3D12CreateDevice") == 0)
        return reinterpret_cast<FARPROC>(&FailCreateDevice);
    return g_GetProcAddress(module, name);
}

class DeviceCreationFailure {
public:
    explicit DeviceCreationFailure(HMODULE module) {
        auto* base = reinterpret_cast<unsigned char*>(module);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        const auto& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!imports.VirtualAddress)
            return;
        auto* descriptor =
            reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
        for (; descriptor->Name; ++descriptor) {
            if (!descriptor->OriginalFirstThunk)
                continue;
            auto* names =
                reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
            auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots) {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                    continue;
                const auto* entry =
                    reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(entry->Name), "GetProcAddress") != 0)
                    continue;
                DWORD protection = 0;
                if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE,
                                    &protection))
                    return;
                slot_ = &slots->u1.Function;
                original_ = *slot_;
                g_GetProcAddress = reinterpret_cast<GetProcAddressFn>(original_);
                *slot_ = reinterpret_cast<ULONG_PTR>(&ResolveProcAddress);
                VirtualProtect(slot_, sizeof(*slot_), protection, &protection);
                return;
            }
        }
    }

    ~DeviceCreationFailure() {
        if (slot_) {
            DWORD protection = 0;
            if (VirtualProtect(slot_, sizeof(*slot_), PAGE_READWRITE, &protection)) {
                *slot_ = original_;
                VirtualProtect(slot_, sizeof(*slot_), protection, &protection);
            }
        }
    }

    explicit operator bool() const {
        return slot_ != nullptr;
    }

private:
    ULONG_PTR* slot_ = nullptr;
    ULONG_PTR original_ = 0;
};

bool TestFenceTimeout(HMODULE module, const LuxForgeApi& api, LuxForgeDevice* device) {
    const auto hold = reinterpret_cast<ID3D12Fence* (*)(LuxForgeDevice*, uint64_t*)>(
        GetProcAddress(module, "LuxForgeTestHoldNextSlot"));
    uint64_t value = 0;
    auto* fence = hold ? hold(device, &value) : nullptr;
    if (!fence)
        return false;
    LuxForgeStats before{}, after{};
    api.stats(device, &before);
    std::jthread release([&] {
        Sleep(180);
        fence->Signal(value);
    });
    const auto first = api.beginFrame(device);
    const auto retry = first == LUX_FORGE_FRAME_TIMEOUT ? api.beginFrame(device) : first;
    api.stats(device, &after);
    release.join();
    if (retry == LUX_FORGE_FRAME_READY)
        api.endFrame(device);
    return first == LUX_FORGE_FRAME_TIMEOUT && retry == LUX_FORGE_FRAME_TIMEOUT &&
           before.liveBuffers == after.liveBuffers && before.bufferBytes == after.bufferBytes &&
           before.pendingDeletes == after.pendingDeletes &&
           api.beginFrame(device) == LUX_FORGE_FRAME_READY && api.clear(device, 0, 0, 0, 1) &&
           api.endFrame(device) && api.waitIdle(device);
}

bool TestSkinLifetime(const LuxForgeApi& api, LuxForgeDevice* device) {
    if (!api.waitIdle(device) || api.createSkinInstance(device, 0))
        return false;
    LuxForgeStats baseline{}, single{}, shared{}, released{};
    api.stats(device, &baseline);
    const float seed[12] = {};
    const auto first = api.createSkinBuffer(device, 1, 1, seed, 3);
    api.stats(device, &single);
    const auto second = api.createSkinInstance(device, first);
    api.stats(device, &shared);
    if (!first || !second || first == second ||
        shared.bufferBytes - single.bufferBytes + sizeof(seed) !=
            single.bufferBytes - baseline.bufferBytes)
        return false;
    const float palette[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (api.beginFrame(device) != LUX_FORGE_FRAME_READY ||
        !api.updateSkinBuffer(device, first, palette, 1) ||
        !api.updateSkinBuffer(device, second, palette, 1))
        return false;
    api.destroyBuffer(device, first);
    if (api.createSkinInstance(device, first) || !api.endFrame(device) || !api.waitIdle(device))
        return false;
    api.stats(device, &released);
    if (released.bufferBytes != single.bufferBytes || released.liveBuffers != single.liveBuffers ||
        api.beginFrame(device) != LUX_FORGE_FRAME_READY ||
        !api.updateSkinBuffer(device, second, palette, 1))
        return false;
    api.destroyBuffer(device, second);
    if (!api.endFrame(device) || !api.waitIdle(device))
        return false;
    api.stats(device, &released);
    return released.bufferBytes == baseline.bufferBytes &&
           released.liveBuffers == baseline.liveBuffers &&
           released.validationErrors == baseline.validationErrors;
}

bool TestSwapChainRecovery(HMODULE module, const LuxForgeApi& api, LuxForgeDevice* device) {
    const auto failNext = reinterpret_cast<void (*)()>(
        GetProcAddress(module, "LuxForgeTestFailNextSwapChainCreation"));
    if (!failNext) {
        std::puts("Missing swap chain failure hook");
        return false;
    }
    uint32_t width = 0, height = 0;
    api.size(device, &width, &height);
    const uint32_t resizeWidth = width + 16, resizeHeight = height + 16;
    failNext();
    const bool resizeFailed = !api.resize(device, resizeWidth, resizeHeight) &&
                              std::strstr(api.lastError(device), "Swap chain could not be resized");
    api.size(device, &width, &height);
    if (!resizeFailed || width || height || !api.resize(device, resizeWidth, resizeHeight)) {
        std::printf("Swap chain resize recovery failed: %s\n", api.lastError(device));
        return false;
    }

    api.size(device, &width, &height);
    if (!width || !height)
        return false;
    const uint32_t recoveredWidth = width, recoveredHeight = height;
    failNext();
    const bool vsyncFailed =
        !api.setVSync(device, 1) && std::strstr(api.lastError(device), "VSync change failed");
    api.size(device, &width, &height);
    if (!vsyncFailed || width || height || !api.resize(device, recoveredWidth, recoveredHeight)) {
        std::printf("Swap chain VSync recovery failed: %s\n", api.lastError(device));
        return false;
    }

    LuxForgeStats before = {}, after = {};
    api.stats(device, &before);
    if (!api.setVSync(device, 0))
        return false;
    api.stats(device, &after);
    if (before.swapchainRecreations != 2 ||
        before.swapchainRecreations != after.swapchainRecreations)
        return false;

    failNext();
    if (api.setVSync(device, 1) || !api.setVSync(device, 1)) {
        std::printf("Swap chain VSync retry failed: %s\n", api.lastError(device));
        return false;
    }
    api.stats(device, &after);
    const bool ready = after.swapchainRecreations == 3 &&
                       api.beginFrame(device) == LUX_FORGE_FRAME_READY &&
                       api.clear(device, 0, 0, 0, 1) && api.endFrame(device);
    std::printf("%s: swap chain resize and VSync failure recovery\n", ready ? "PASS" : "FAIL");
    return ready;
}
} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HMODULE module = LoadLibraryW(L"LuxForge.dll");
    if (!module)
        return 1;
    const auto getApi =
        reinterpret_cast<LuxForgeGetApiFn>(GetProcAddress(module, "LuxForgeGetApi"));
    const auto* api = getApi ? getApi() : nullptr;
    if (!api || api->version != LUX_FORGE_API_VERSION)
        return 1;
    HWND window =
        CreateWindowExW(0, L"STATIC", L"Forge initialization regression", WS_OVERLAPPEDWINDOW, 0, 0,
                        320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window)
        return 1;
    LuxForgeInitDesc desc = {};
    desc.nativeWindow = window;
    desc.windowType = LUX_FORGE_WINDOW_WIN32;
    desc.width = 320;
    desc.height = 240;
    desc.gpuTimeoutNs = 10'000'000;
    bool passed = true;
    {
        DeviceCreationFailure failure(module);
        if (!failure)
            return 1;
        for (int attempt = 0; attempt < 2; ++attempt) {
            char error[512] = {};
            auto* device = api->create(&desc, error, sizeof(error));
            passed = passed && !device && std::strstr(error, "HRESULT 0x887A0004") &&
                     std::strstr(error, "D3D12 device creation failed");
            std::printf("Injected failure %d: %s\n", attempt + 1, error);
            if (device)
                api->destroy(device);
        }
        for (unsigned stage = 1; stage <= 3; ++stage) {
            g_FailCreationStage = stage;
            g_CreationStages.clear();
            const auto previousFailures = g_FailedDeviceCalls;
            char error[512] = {};
            auto* device = api->create(&desc, error, sizeof(error));
            passed = passed && !device && g_FailedDeviceCalls > previousFailures &&
                     std::strstr(error, "HRESULT 0x887A0004") &&
                     std::strstr(error, "D3D12 device creation failed");
            std::printf("Injected creation stage %u: %s\n", stage, error);
            if (device)
                api->destroy(device);
        }
    }
    passed = passed && g_FailedDeviceCalls >= 8;
    const auto failAfterDepth = reinterpret_cast<void (*)()>(
        GetProcAddress(module, "LuxForgeTestFailDeviceCheckAfterDepthTarget"));
    if (!failAfterDepth) {
        std::puts("Missing late initialization failure hook");
        passed = false;
    } else {
        for (int attempt = 0; attempt < 2; ++attempt) {
            failAfterDepth();
            char error[512] = {};
            auto* device = api->create(&desc, error, sizeof(error));
            passed = !device &&
                     std::strstr(error, "GPU device was lost after depth target creation") &&
                     passed;
            std::printf("Injected depth target device loss %d: %s\n", attempt + 1, error);
            if (device)
                api->destroy(device);
        }
    }
    char error[512] = {};
    auto* device = api->create(&desc, error, sizeof(error));
    if (!device) {
        std::printf("Recovery failed: %s\n", error);
        passed = false;
    } else {
        LuxForgeInfo info = {};
        api->getInfo(device, &info);
        std::printf("Recovered GPU: %s (%s)\n", info.deviceName, info.apiName);
        passed = TestSwapChainRecovery(module, *api, device) && passed;
        const bool skinLifetime = TestSkinLifetime(*api, device);
        std::printf("%s: shared skin lifetime and queued deletion\n",
                    skinLifetime ? "PASS" : "FAIL");
        passed = skinLifetime && passed;
        const bool timeout = TestFenceTimeout(module, *api, device);
        std::printf("%s: frame fence timeout retains the slot and recovers\n",
                    timeout ? "PASS" : "FAIL");
        passed = timeout && passed;
        api->destroy(device);
    }
    DestroyWindow(window);
    FreeLibrary(module);
    std::printf("%s: D3D12 initialization failure and recovery\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}
