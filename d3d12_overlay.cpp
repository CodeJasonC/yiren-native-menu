#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <unordered_map>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_shared.h"

namespace
{

using PFN_CreateDXGIFactory = HRESULT (WINAPI *)(REFIID, void **);
using PFN_CreateDXGIFactory1 = HRESULT (WINAPI *)(REFIID, void **);
using PFN_CreateDXGIFactory2 = HRESULT (WINAPI *)(UINT, REFIID, void **);
using PFN_CreateSwapChain = HRESULT (STDMETHODCALLTYPE *)(IDXGIFactory *, IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **);
using PFN_CreateSwapChainForHwnd = HRESULT (STDMETHODCALLTYPE *)(IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **);
using PFN_Present = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT);
using PFN_Present1 = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain1 *, UINT, UINT, const DXGI_PRESENT_PARAMETERS *);
using PFN_ResizeBuffers = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using PFN_ResizeBuffers1 = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain3 *, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT *, IUnknown *const *);

std::mutex g_hooksMutex;
bool g_minHookReady = false;
bool g_factoryHooksInstalled = false;
bool g_presentHooksInstalled = false;

PFN_CreateDXGIFactory oCreateDXGIFactory = nullptr;
PFN_CreateDXGIFactory1 oCreateDXGIFactory1 = nullptr;
PFN_CreateDXGIFactory2 oCreateDXGIFactory2 = nullptr;
PFN_CreateSwapChain oCreateSwapChain = nullptr;
PFN_CreateSwapChainForHwnd oCreateSwapChainForHwnd = nullptr;
PFN_Present oPresent = nullptr;
PFN_Present1 oPresent1 = nullptr;
PFN_ResizeBuffers oResizeBuffers = nullptr;
PFN_ResizeBuffers1 oResizeBuffers1 = nullptr;

ID3D12Device *g_device = nullptr;
ID3D12CommandQueue *g_queue = nullptr;
IDXGISwapChain *g_swapchain = nullptr;
IDXGISwapChain3 *g_swapchain3 = nullptr;
DXGI_FORMAT g_rtvFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
UINT g_bufferCount = 0;
UINT g_swapWidth = 0;
UINT g_swapHeight = 0;
HWND g_swapHwnd = nullptr;
std::atomic<bool> g_overlayActive{ false };
bool g_initAttempted = false;
std::recursive_mutex g_overlayMutex;

ID3D12DescriptorHeap *g_srvHeap = nullptr;
ID3D12DescriptorHeap *g_rtvHeap = nullptr;
ID3D12Fence *g_fence = nullptr;
HANDLE g_fenceEvent = nullptr;
UINT64 g_fenceValue = 0;
ImGuiContext *g_imgui = nullptr;
UINT g_iconSrvNext = 256;
constexpr UINT kSrvDescriptorCount = 512;
constexpr UINT kIconSrvStart = 256;
std::mutex g_srvMutex;
std::vector<UINT> g_srvFreeList;
std::unordered_map<ID3D12Resource *, UINT64> g_iconTextureSrvs;
std::atomic<DWORD> g_lastGpuTimeoutLog{ 0 };



constexpr UINT kOverlayFrameSlots = 4;
struct OverlayFrameSlot
{
    ID3D12CommandAllocator *allocator = nullptr;
    ID3D12GraphicsCommandList *list = nullptr;
    UINT64 fenceValue = 0;
};
OverlayFrameSlot g_frameSlots[kOverlayFrameSlots];
UINT g_frameSlotCursor = 0;

void Log(const std::wstring &text)
{
    EspOverlayLog(L"[D3D12 overlay] " + text);
}

void *GetVTableFunction(void *object, size_t index)
{
    if (!object)
        return nullptr;
    void **vtable = *reinterpret_cast<void ***>(object);
    return vtable ? vtable[index] : nullptr;
}

bool PatchVTableSlot(void *object, size_t index, void *detour, void **original,
                     const wchar_t *name)
{
    if (!object || !detour)
        return false;
    void **vtable = *reinterpret_cast<void ***>(object);
    if (!vtable)
        return false;
    void **slot = &vtable[index];
    if (*slot == detour)
        return true;
    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &oldProtect))
        return false;
    void *previous = InterlockedExchangePointer(slot, detour);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void *), oldProtect, &ignored);
    if (original)
        *original = previous;
    Log(L"vtable slot hooked: " + std::wstring(name));
    return true;
}

void InitSrvFreeList()
{
    std::lock_guard<std::mutex> lock(g_srvMutex);
    g_srvFreeList.clear();
    g_srvFreeList.reserve(kIconSrvStart);
    for (UINT i = 0; i < kIconSrvStart; ++i)
        g_srvFreeList.push_back(i);
    g_iconSrvNext = kIconSrvStart;
}

UINT SrvDescriptorIndex(const D3D12_CPU_DESCRIPTOR_HANDLE &cpu)
{
    if (!g_srvHeap || !g_device)
        return kSrvDescriptorCount;
    const UINT increment = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const SIZE_T base = g_srvHeap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (cpu.ptr < base || increment == 0)
        return kSrvDescriptorCount;
    const SIZE_T index = (cpu.ptr - base) / increment;
    return index < kSrvDescriptorCount ? static_cast<UINT>(index) : kSrvDescriptorCount;
}

void SrvAlloc(ImGui_ImplDX12_InitInfo *info, D3D12_CPU_DESCRIPTOR_HANDLE *cpu,
              D3D12_GPU_DESCRIPTOR_HANDLE *gpu)
{
    (void)info;
    if (!g_srvHeap || !g_device)
        return;
    UINT index = 0;
    {
        std::lock_guard<std::mutex> lock(g_srvMutex);
        if (g_srvFreeList.empty())
            return;
        index = g_srvFreeList.back();
        g_srvFreeList.pop_back();
    }
    const UINT increment = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    *cpu = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
    *gpu = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    cpu->ptr += static_cast<SIZE_T>(index) * increment;
    gpu->ptr += static_cast<UINT64>(index) * increment;
}

void SrvFree(ImGui_ImplDX12_InitInfo *info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
             D3D12_GPU_DESCRIPTOR_HANDLE gpu)
{
    (void)info;
    (void)gpu;
    const UINT index = SrvDescriptorIndex(cpu);
    if (index >= kIconSrvStart)
        return;
    std::lock_guard<std::mutex> lock(g_srvMutex);
    g_srvFreeList.push_back(index);
}

bool WaitForOverlayGpu(DWORD timeoutMs, UINT64 fenceValue = 0)
{
    if (fenceValue == 0)
        fenceValue = g_fenceValue;
    if (!g_fence || fenceValue == 0)
        return true;
    const UINT64 completed = g_fence->GetCompletedValue();
    if (completed == UINT64_MAX)
        return false;
    if (completed >= fenceValue)
        return true;
    if (timeoutMs == 0)
        return false;
    if (FAILED(g_fence->SetEventOnCompletion(fenceValue, g_fenceEvent)))
        return false;
    const DWORD wait = WaitForSingleObject(g_fenceEvent, timeoutMs);
    if (wait == WAIT_OBJECT_0)
        return true;
    const DWORD now = GetTickCount();
    DWORD previous = g_lastGpuTimeoutLog.load();
    if (now - previous > 3000 && g_lastGpuTimeoutLog.compare_exchange_strong(previous, now))
        Log(L"overlay GPU fence wait timed out");
    return false;
}

bool HasOverlayCommandResources()
{
    for (const OverlayFrameSlot &slot : g_frameSlots)
        if (slot.allocator || slot.list)
            return true;
    return false;
}

void InvalidateOverlayImGuiObjects()
{
    if (!g_imgui)
        return;
    std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
    ImGui::SetCurrentContext(g_imgui);
    ImGui_ImplDX12_InvalidateDeviceObjects();
}

bool EnsureOverlayCommandResources();
void ReleaseOverlayCommandResources();

void ReleaseOverlayResourcesForResize(bool allowWait = true)
{
    std::lock_guard<std::recursive_mutex> lock(g_overlayMutex);
    if (!g_imgui && !HasOverlayCommandResources() && !g_overlayActive.load())
        return;
    if (!WaitForOverlayGpu(allowWait ? 5000 : 0))
    {
        Log(L"overlay GPU busy, skipping swapchain-release preflight");
        return;
    }
    if (g_imgui)
        InvalidateOverlayImGuiObjects();
    ReleaseOverlayCommandResources();
}

HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain *self, UINT syncInterval, UINT flags);
HRESULT STDMETHODCALLTYPE Present1Hook(IDXGISwapChain1 *self, UINT syncInterval, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS *params);
HRESULT STDMETHODCALLTYPE ResizeBuffersHook(IDXGISwapChain *self, UINT bufferCount,
                                            UINT width, UINT height, DXGI_FORMAT newFormat,
                                            UINT flags);
HRESULT STDMETHODCALLTYPE ResizeBuffers1Hook(IDXGISwapChain3 *self, UINT bufferCount,
                                             UINT width, UINT height, DXGI_FORMAT newFormat,
                                             UINT flags, const UINT *nodeMask,
                                             IUnknown *const *presentQueue);

void InstallPresentHooks(IDXGISwapChain *swapChain)
{
    if (!swapChain)
        return;
    std::lock_guard<std::mutex> lock(g_hooksMutex);
    if (g_presentHooksInstalled)
        return;
    g_presentHooksInstalled = true;
    PatchVTableSlot(swapChain, 8, reinterpret_cast<void *>(&PresentHook),
                    reinterpret_cast<void **>(&oPresent), L"Present");
    PatchVTableSlot(swapChain, 22, reinterpret_cast<void *>(&Present1Hook),
                    reinterpret_cast<void **>(&oPresent1), L"Present1");
    PatchVTableSlot(swapChain, 13, reinterpret_cast<void *>(&ResizeBuffersHook),
                    reinterpret_cast<void **>(&oResizeBuffers), L"ResizeBuffers");
    PatchVTableSlot(swapChain, 38, reinterpret_cast<void *>(&ResizeBuffers1Hook),
                    reinterpret_cast<void **>(&oResizeBuffers1), L"ResizeBuffers1");
    Log(L"Present/ResizeBuffers vtable hooks installed");
}

bool IsReadablePointer(const void *address, size_t size)
{
    if (!address || size == 0)
        return false;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(address, &mbi, sizeof(mbi)) == 0)
        return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const uintptr_t begin = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = begin + size;
    return end >= begin && end <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}

bool LooksLikeExecutableModule(const void *address)
{
    if (!address)
        return false;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(address), &module) ||
        !module)
        return false;
    return true;
}

bool LooksLikeComObject(const void *object)
{
    if (!IsReadablePointer(object, sizeof(void *)))
        return false;
    const void *vtable = nullptr;
    std::memcpy(&vtable, object, sizeof(vtable));
    if (!IsReadablePointer(vtable, sizeof(void *)))
        return false;
    return LooksLikeExecutableModule(vtable);
}

bool IsD3D12QueueModule(const void *vtable)
{
    if (!vtable)
        return false;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(vtable), &module) ||
        !module)
        return false;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(module, path, MAX_PATH))
        return false;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"d3d12.dll") == 0 || _wcsicmp(name, L"D3D12Core.dll") == 0;
}

bool IsDirectQueueOnDevice(ID3D12CommandQueue *queue, ID3D12Device *device)
{
    if (!queue || !device)
        return false;
    const D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
    if (desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
        return false;
    ID3D12Device *queueDevice = nullptr;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&queueDevice))) || !queueDevice)
        return false;
    const bool same = queueDevice == device;
    queueDevice->Release();
    return same;
}

ID3D12CommandQueue *TryQueuePointer(const void *pointer, ID3D12Device *device)
{
    if (!LooksLikeComObject(pointer))
        return nullptr;
    ID3D12CommandQueue *queue = nullptr;
    IUnknown *unknown = const_cast<IUnknown *>(reinterpret_cast<const IUnknown *>(pointer));
    if (SUCCEEDED(unknown->QueryInterface(IID_PPV_ARGS(&queue))) && queue)
    {
        if (IsDirectQueueOnDevice(queue, device))
            return queue;
        queue->Release();
    }
    return nullptr;
}

bool IsRealQueueObject(const void *pointer)
{
    if (!LooksLikeComObject(pointer))
        return false;
    const void *vtable = nullptr;
    std::memcpy(&vtable, pointer, sizeof(vtable));
    return IsD3D12QueueModule(vtable);
}

ID3D12CommandQueue *ResolveSwapChainQueue(IDXGISwapChain *swapChain,
                                          ID3D12CommandQueue *candidate,
                                          ID3D12Device *device)
{
    ID3D12CommandQueue *queue = nullptr;





    const void *stored = nullptr;
    const char *objectBytes = reinterpret_cast<const char *>(swapChain);
    if (IsReadablePointer(objectBytes + 0x140, sizeof(stored)))
    {
        std::memcpy(&stored, objectBytes + 0x140, sizeof(stored));
        queue = TryQueuePointer(stored, device);
        if (queue)
        {
            Log(L"resolved swapchain queue from DXGI object at +0x140");
            return queue;
        }
    }


    if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&queue))) && queue)
    {
        if (IsDirectQueueOnDevice(queue, device))
        {
            Log(L"resolved swapchain queue from GetDevice");
            return queue;
        }
        queue->Release();
        queue = nullptr;
    }



    for (size_t offset = 0; offset < 0x800; offset += sizeof(void *))
    {
        void *storedPointer = nullptr;
        if (!IsReadablePointer(objectBytes + offset, sizeof(storedPointer)))
            continue;
        std::memcpy(&storedPointer, objectBytes + offset, sizeof(storedPointer));
        if (!LooksLikeComObject(storedPointer))
            continue;
        const void *vtable = nullptr;
        std::memcpy(&vtable, storedPointer, sizeof(vtable));
        if (!IsD3D12QueueModule(vtable))
            continue;
        queue = TryQueuePointer(storedPointer, device);
        if (queue)
        {
            Log(std::wstring(L"resolved swapchain queue by object scan at +0x") +
                std::to_wstring(offset));
            return queue;
        }
    }

    if (candidate && IsDirectQueueOnDevice(candidate, device))
    {
        candidate->AddRef();
        Log(L"swapchain queue resolved from CreateSwapChain argument");
        return candidate;
    }
    return nullptr;
}

void CaptureSwapChain(IUnknown *deviceOrQueue, IDXGISwapChain *swapChain, HWND hwnd)
{
    if (!deviceOrQueue || !swapChain)
        return;
    ID3D12CommandQueue *queue = nullptr;
    if (FAILED(deviceOrQueue->QueryInterface(IID_PPV_ARGS(&queue))) || !queue)
        return;
    ID3D12Device *device = nullptr;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))) || !device)
    {
        queue->Release();
        return;
    }
    if (ID3D12CommandQueue *resolved = ResolveSwapChainQueue(swapChain, queue, device))
    {
        if (resolved != queue)
        {
            Log(std::wstring(L"queue switch passed=") +
                std::to_wstring(reinterpret_cast<uintptr_t>(queue)) +
                L" resolved=" + std::to_wstring(reinterpret_cast<uintptr_t>(resolved)));
            queue->Release();
            queue = resolved;
        }
        else
        {
            resolved->Release();
        }
    }
    IDXGISwapChain3 *swap3 = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&swap3))) || !swap3)
    {
        device->Release();
        queue->Release();
        return;
    }
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    DXGI_SWAP_CHAIN_DESC oldDesc = {};
    if (FAILED(swapChain->GetDesc(&oldDesc)))
    {
        device->Release();
        queue->Release();
        swap3->Release();
        return;
    }
    desc.Width = oldDesc.BufferDesc.Width;
    desc.Height = oldDesc.BufferDesc.Height;
    desc.Format = oldDesc.BufferDesc.Format;
    desc.BufferCount = oldDesc.BufferCount;
    if (!hwnd)
    {
        IDXGISwapChain1 *swap1 = nullptr;
        if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&swap1))) && swap1)
        {
            swap1->GetHwnd(&hwnd);
            swap1->Release();
        }
    }
    if ((desc.Width == 0 || desc.Height == 0) && hwnd)
    {
        RECT rc = {};
        if (GetClientRect(hwnd, &rc))
        {
            desc.Width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
            desc.Height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        }
    }

    std::lock_guard<std::recursive_mutex> overlayLock(g_overlayMutex);
    if (!g_swapchain)
    {
        g_device = device;
        g_queue = queue;
        g_swapchain = swapChain;
        g_swapchain3 = swap3;
        g_swapHwnd = hwnd;
        g_rtvFormat = desc.Format;
        g_bufferCount = desc.BufferCount;
        g_swapWidth = desc.Width;
        g_swapHeight = desc.Height;
        device = nullptr;
        queue = nullptr;
        Log(std::wstring(L"captured D3D12 swapchain format=") + std::to_wstring(g_rtvFormat) +
            L" buffers=" + std::to_wstring(g_bufferCount) +
            L" size=" + std::to_wstring(g_swapWidth) + L"x" + std::to_wstring(g_swapHeight));
        InstallPresentHooks(swapChain);
    }
    else if (g_device == device && g_queue == queue)
    {
        if (g_swapchain != swapChain)
        {
            const bool formatChanged = desc.Format != g_rtvFormat;
            if (g_overlayActive.load() && g_imgui)
            {
                WaitForOverlayGpu(3000);
                InvalidateOverlayImGuiObjects();
            }
            g_swapchain = swapChain;
            g_swapchain3 = swap3;
            g_swapHwnd = hwnd;
            g_rtvFormat = desc.Format;
            g_bufferCount = desc.BufferCount;
            g_swapWidth = desc.Width;
            g_swapHeight = desc.Height;
            if (formatChanged)
            {
                Log(L"recreated swapchain format changed, disabling overlay");
                g_overlayActive.store(false);
            }
            Log(L"game swapchain replaced, overlay resources invalidated");
        }
    }
    else
    {
        Log(L"game device/queue changed, keeping existing overlay target");
    }

    if (device)
        device->Release();
    if (queue)
        queue->Release();
    if (swap3)
        swap3->Release();
}

HRESULT STDMETHODCALLTYPE CreateSwapChainDetour(IDXGIFactory *self, IUnknown *device,
                                                DXGI_SWAP_CHAIN_DESC *desc,
                                                IDXGISwapChain **ppSwapChain)
{
    ReleaseOverlayResourcesForResize(false);
    HRESULT hr = oCreateSwapChain(self, device, desc, ppSwapChain);
    if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain)
    {
        IDXGISwapChain1 *sc1 = nullptr;
        HWND hwnd = nullptr;
        if (SUCCEEDED((*ppSwapChain)->QueryInterface(IID_PPV_ARGS(&sc1))) && sc1)
        {
            sc1->GetHwnd(&hwnd);
            sc1->Release();
        }
        CaptureSwapChain(device, *ppSwapChain, hwnd);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateSwapChainForHwndDetour(IDXGIFactory2 *self, IUnknown *device,
                                                       HWND hwnd,
                                                       const DXGI_SWAP_CHAIN_DESC1 *desc,
                                                       const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                                       IDXGIOutput *output,
                                                       IDXGISwapChain1 **ppSwapChain)
{
    ReleaseOverlayResourcesForResize(false);
    HRESULT hr = oCreateSwapChainForHwnd(self, device, hwnd, desc, fullscreen, output,
                                         ppSwapChain);
    if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain)
        CaptureSwapChain(device, *ppSwapChain, hwnd);
    return hr;
}

void EnsureFactoryHooks(void *factory)
{
    if (!factory || !g_minHookReady)
        return;
    std::lock_guard<std::mutex> lock(g_hooksMutex);
    if (g_factoryHooksInstalled)
        return;
    IDXGIFactory2 *factory2 = nullptr;
    if (FAILED(static_cast<IDXGIFactory *>(factory)->QueryInterface(IID_PPV_ARGS(&factory2))) || !factory2)
        return;
    g_factoryHooksInstalled = true;

    PatchVTableSlot(factory2, 10, reinterpret_cast<void *>(&CreateSwapChainDetour),
                    reinterpret_cast<void **>(&oCreateSwapChain),
                    L"factory CreateSwapChain");
    PatchVTableSlot(factory2, 15, reinterpret_cast<void *>(&CreateSwapChainForHwndDetour),
                    reinterpret_cast<void **>(&oCreateSwapChainForHwnd),
                    L"factory CreateSwapChainForHwnd");
    factory2->Release();
    Log(L"factory swapchain vtable hooks installed");
}

HRESULT WINAPI HookCreateDXGIFactory(REFIID riid, void **ppFactory)
{
    HRESULT hr = oCreateDXGIFactory(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory)
        EnsureFactoryHooks(*ppFactory);
    return hr;
}

HRESULT WINAPI HookCreateDXGIFactory1(REFIID riid, void **ppFactory)
{
    HRESULT hr = oCreateDXGIFactory1(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory)
        EnsureFactoryHooks(*ppFactory);
    return hr;
}

HRESULT WINAPI HookCreateDXGIFactory2(UINT flags, REFIID riid, void **ppFactory)
{
    HRESULT hr = oCreateDXGIFactory2(flags, riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory)
        EnsureFactoryHooks(*ppFactory);
    return hr;
}

bool InstallExportHooks()
{
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (!dxgi)
        dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi)
        return false;
    if (!g_minHookReady)
    {
        const MH_STATUS status = MH_Initialize();
        if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
            return false;
        g_minHookReady = true;
    }
    auto hook = [](const char *name, LPVOID detour, LPVOID *original)
    {
        FARPROC target = GetProcAddress(GetModuleHandleW(L"dxgi.dll"), name);
        if (!target)
            return false;
        if (MH_CreateHook(reinterpret_cast<LPVOID>(target), detour, original) != MH_OK)
            return false;
        return MH_EnableHook(reinterpret_cast<LPVOID>(target)) == MH_OK;
    };
    bool any = false;
    if (hook("CreateDXGIFactory2", reinterpret_cast<LPVOID>(&HookCreateDXGIFactory2),
             reinterpret_cast<LPVOID *>(&oCreateDXGIFactory2)))
        any = true;
    if (hook("CreateDXGIFactory1", reinterpret_cast<LPVOID>(&HookCreateDXGIFactory1),
             reinterpret_cast<LPVOID *>(&oCreateDXGIFactory1)))
        any = true;
    if (hook("CreateDXGIFactory", reinterpret_cast<LPVOID>(&HookCreateDXGIFactory),
             reinterpret_cast<LPVOID *>(&oCreateDXGIFactory)))
        any = true;
    Log(any ? L"DXGI factory exports hooked" : L"DXGI factory hooks failed");
    return any;
}

bool EnsureOverlayCommandResources()
{
    if (!g_device)
        return false;
    for (OverlayFrameSlot &slot : g_frameSlots)
    {
        if (!slot.allocator &&
            FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    IID_PPV_ARGS(&slot.allocator))))
            return false;
        if (!slot.list)
        {
            if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   slot.allocator, nullptr,
                                                   IID_PPV_ARGS(&slot.list))))
                return false;
            if (FAILED(slot.list->Close()))
                return false;
        }
        if (!slot.allocator || !slot.list)
            return false;
    }
    return true;
}

void ReleaseOverlayCommandResources()
{
    for (OverlayFrameSlot &slot : g_frameSlots)
    {
        if (slot.list)
        {
            slot.list->Release();
            slot.list = nullptr;
        }
        if (slot.allocator)
        {
            slot.allocator->Release();
            slot.allocator = nullptr;
        }
        slot.fenceValue = 0;
    }
}

bool InitializeOverlay()
{
    if (g_overlayActive.load())
        return true;
    if (g_initAttempted)
        return false;
    g_initAttempted = true;
    if (!g_device || !g_queue || !g_swapchain || !g_swapchain3)
        return false;

    D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = kSrvDescriptorCount;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g_device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&g_srvHeap))))
    {
        Log(L"srv heap failed");
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = kOverlayFrameSlots;
    if (FAILED(g_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&g_rtvHeap))))
    {
        Log(L"rtv heap failed");
        return false;
    }
    InitSrvFreeList();
    if (!EnsureOverlayCommandResources())
    {
        Log(L"command resources failed");
        return false;
    }
    if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))))
    {
        Log(L"fence failed");
        return false;
    }
    g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_fenceEvent)
    {
        Log(L"fence event failed");
        return false;
    }

    std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
    g_imgui = ImGui::CreateContext();
    if (!g_imgui)
    {
        Log(L"ImGui context failed");
        return false;
    }
    ImGui::SetCurrentContext(g_imgui);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImFont *font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", 16.0f,
                                                 nullptr, io.Fonts->GetGlyphRangesChineseFull());
    if (!font)
        io.Fonts->AddFontDefault();

    ImGui_ImplDX12_InitInfo info;
    info.Device = g_device;
    info.CommandQueue = g_queue;
    info.NumFramesInFlight = kOverlayFrameSlots;
    info.RTVFormat = g_rtvFormat;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = g_srvHeap;
    info.SrvDescriptorAllocFn = &SrvAlloc;
    info.SrvDescriptorFreeFn = &SrvFree;
    if (!ImGui_ImplDX12_Init(&info))
    {
        Log(L"ImGui DX12 init failed");
        return false;
    }
    g_overlayActive.store(true);
    Log(L"overlay initialized with game D3D12 device/queue");
    return true;
}

bool RenderOverlayFrame(IDXGISwapChain *self)
{
    std::lock_guard<std::recursive_mutex> overlayLock(g_overlayMutex);
    if (!self || self != g_swapchain)
        return false;


    if (!g_swapHwnd || !IsWindowVisible(g_swapHwnd) || IsIconic(g_swapHwnd))
        return false;
    if (!g_overlayActive.load() && !InitializeOverlay())
        return false;
    if (g_swapWidth == 0 || g_swapHeight == 0 || !EnsureOverlayCommandResources())
        return false;

    OverlayFrameSlot &slot = g_frameSlots[g_frameSlotCursor];
    if (slot.fenceValue && !WaitForOverlayGpu(1000, slot.fenceValue))
        return false;
    ID3D12Resource *backBuffer = nullptr;
    const UINT index = g_swapchain3->GetCurrentBackBufferIndex();
    if (FAILED(g_swapchain3->GetBuffer(index, IID_PPV_ARGS(&backBuffer))) || !backBuffer)
        return false;
    if (FAILED(slot.allocator->Reset()) ||
        FAILED(slot.list->Reset(slot.allocator, nullptr)))
    {
        backBuffer->Release();
        Log(L"overlay command reset failed");
        g_overlayActive.store(false);
        return false;
    }

    std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
    ImGui::SetCurrentContext(g_imgui);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(g_swapWidth), static_cast<float>(g_swapHeight));
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    DrawEspOverlayImGui();
    ImGui::Render();

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = backBuffer;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    slot.list->ResourceBarrier(1, &barrier);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(g_frameSlotCursor) *
               g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_device->CreateRenderTargetView(backBuffer, nullptr, rtv);
    slot.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ID3D12DescriptorHeap *heaps[] = { g_srvHeap };
    slot.list->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), slot.list);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    slot.list->ResourceBarrier(1, &barrier);
    if (FAILED(slot.list->Close()))
    {
        backBuffer->Release();
        Log(L"overlay command close failed");
        g_overlayActive.store(false);
        return false;
    }
    ID3D12CommandList *lists[] = { slot.list };
    g_queue->ExecuteCommandLists(1, lists);
    const UINT64 fenceValue = ++g_fenceValue;
    const HRESULT signaled = g_queue->Signal(g_fence, fenceValue);
    slot.fenceValue = fenceValue;
    g_frameSlotCursor = (g_frameSlotCursor + 1) % kOverlayFrameSlots;
    backBuffer->Release();
    if (FAILED(signaled))
    {
        Log(L"overlay fence signal failed");
        g_overlayActive.store(false);
        return false;
    }
    return true;
}

HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain *self, UINT syncInterval, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST))
        RenderOverlayFrame(self);
    return oPresent(self, syncInterval, flags);
}

HRESULT STDMETHODCALLTYPE Present1Hook(IDXGISwapChain1 *self, UINT syncInterval, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS *params)
{
    const bool drawn = !(flags & DXGI_PRESENT_TEST) &&
                       RenderOverlayFrame(reinterpret_cast<IDXGISwapChain *>(self));

    DXGI_PRESENT_PARAMETERS fullFrame = {};
    return oPresent1(self, syncInterval, flags, drawn ? &fullFrame : params);
}

HRESULT STDMETHODCALLTYPE ResizeBuffersHook(IDXGISwapChain *self, UINT bufferCount,
                                            UINT width, UINT height, DXGI_FORMAT newFormat,
                                            UINT flags)
{
    std::lock_guard<std::recursive_mutex> overlayLock(g_overlayMutex);
    const bool target = self && self == g_swapchain;
    if (target)
        ReleaseOverlayResourcesForResize();
    const HRESULT hr = oResizeBuffers(self, bufferCount, width, height, newFormat, flags);
    if (target && SUCCEEDED(hr))
    {
        DXGI_SWAP_CHAIN_DESC desc = {};
        if (SUCCEEDED(self->GetDesc(&desc)))
        {
            g_swapWidth = desc.BufferDesc.Width;
            g_swapHeight = desc.BufferDesc.Height;
            if ((g_swapWidth == 0 || g_swapHeight == 0) && g_swapHwnd)
            {
                RECT rc = {};
                if (GetClientRect(g_swapHwnd, &rc))
                {
                    g_swapWidth = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
                    g_swapHeight = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
                }
            }
            g_bufferCount = desc.BufferCount;
            if (desc.BufferDesc.Format != g_rtvFormat)
            {
                Log(L"swapchain format changed, disabling overlay");
                g_overlayActive.store(false);
            }
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE ResizeBuffers1Hook(IDXGISwapChain3 *self, UINT bufferCount,
                                             UINT width, UINT height, DXGI_FORMAT newFormat,
                                             UINT flags, const UINT *nodeMask,
                                             IUnknown *const *presentQueue)
{
    std::lock_guard<std::recursive_mutex> overlayLock(g_overlayMutex);
    const bool target = self && self == g_swapchain3;
    if (target)
        ReleaseOverlayResourcesForResize();
    const HRESULT hr = oResizeBuffers1(self, bufferCount, width, height, newFormat,
                                       flags, nodeMask, presentQueue);
    if (target && SUCCEEDED(hr))
    {
        DXGI_SWAP_CHAIN_DESC desc = {};
        if (SUCCEEDED(self->GetDesc(&desc)))
        {
            g_swapWidth = desc.BufferDesc.Width;
            g_swapHeight = desc.BufferDesc.Height;
            if ((g_swapWidth == 0 || g_swapHeight == 0) && g_swapHwnd)
            {
                RECT rc = {};
                if (GetClientRect(g_swapHwnd, &rc))
                {
                    g_swapWidth = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
                    g_swapHeight = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
                }
            }
            g_bufferCount = desc.BufferCount;
            if (desc.BufferDesc.Format != g_rtvFormat)
            {
                Log(L"swapchain format changed, disabling overlay");
                g_overlayActive.store(false);
            }
        }
    }
    return hr;
}

}

static DXGI_FORMAT OverlayTextureSrvFormat(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_BC1_TYPELESS: return DXGI_FORMAT_BC1_UNORM;
    case DXGI_FORMAT_BC2_TYPELESS: return DXGI_FORMAT_BC2_UNORM;
    case DXGI_FORMAT_BC3_TYPELESS: return DXGI_FORMAT_BC3_UNORM;
    case DXGI_FORMAT_BC7_TYPELESS: return DXGI_FORMAT_BC7_UNORM;
    default: return format;
    }
}

unsigned long long D3D12OverlayCreateTextureSrv(void *nativeTexture)
{
    if (!nativeTexture || !g_overlayActive.load())
        return 0;
    std::lock_guard<std::mutex> lock(g_srvMutex);
    static std::atomic<DWORD> lastFailureLog{ 0 };
    auto fail = [&](const wchar_t *reason) -> unsigned long long {
        const DWORD now = GetTickCount();
        DWORD previous = lastFailureLog.load();
        if (now - previous > 3000 && lastFailureLog.compare_exchange_strong(previous, now))
            Log(L"icon SRV failed: " + std::wstring(reason));
        return 0;
    };
    if (!g_device || !g_srvHeap)
        return 0;
    if (!LooksLikeComObject(nativeTexture))
        return fail(L"texture is not a COM resource");
    if (!g_device)
        return 0;
    ID3D12Resource *resource = static_cast<ID3D12Resource *>(nativeTexture);
    const auto cached = g_iconTextureSrvs.find(resource);
    if (cached != g_iconTextureSrvs.end())
        return cached->second;
    if (g_iconSrvNext >= kSrvDescriptorCount)
        return fail(L"descriptor heap full");
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        desc.SampleDesc.Count != 1 || desc.DepthOrArraySize!=1)
        return fail(L"ImGui requires a single-sample, non-array Texture2D");
    const DXGI_FORMAT format = OverlayTextureSrvFormat(desc.Format);
    if (format == DXGI_FORMAT_UNKNOWN)
        return fail(L"unsupported texture format");
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = format;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels = desc.MipLevels ? desc.MipLevels : 1;
    const UINT index = g_iconSrvNext++;
    const UINT increment = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(index) * increment;
    gpu.ptr += static_cast<UINT64>(index) * increment;
    g_device->CreateShaderResourceView(resource, &srv, cpu);
    resource->AddRef();
    g_iconTextureSrvs.emplace(resource, gpu.ptr);
    Log(L"icon SRV size="+std::to_wstring(desc.Width)+L"x"+std::to_wstring(desc.Height)+
        L" format="+std::to_wstring(static_cast<int>(desc.Format))+L" mip_levels="+std::to_wstring(desc.MipLevels));
    return static_cast<unsigned long long>(gpu.ptr);
}

bool D3D12OverlayIsActive()
{
    return g_overlayActive.load();
}

DWORD WINAPI D3D12OverlayThread(LPVOID)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    InstallExportHooks();
    return 0;
}
