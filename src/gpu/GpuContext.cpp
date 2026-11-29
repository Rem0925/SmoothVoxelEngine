#include "gpu/GpuContext.hpp"
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>
#include <sstream>
#include <vector>

namespace {

inline WGPUStringView to_wgpu_str(const char* s) {
    WGPUStringView sv;
    sv.data = s;
    sv.length = s ? WGPU_STRLEN : 0;
    return sv;
}

inline std::string from_wgpu_str(WGPUStringView sv) {
    if (!sv.data || sv.length == 0) return {};
    if (sv.length == WGPU_STRLEN) return std::string(sv.data);
    return std::string(sv.data, sv.length);
}

const char* backend_to_str(WGPUBackendType b) {
    switch (b) {
        case WGPUBackendType_D3D12:   return "DX12";
        case WGPUBackendType_Vulkan:  return "Vulkan";
        case WGPUBackendType_D3D11:   return "DX11";
        case WGPUBackendType_OpenGL:  return "OpenGL";
        case WGPUBackendType_OpenGLES:return "OpenGLES";
        case WGPUBackendType_Metal:   return "Metal";
        case WGPUBackendType_WebGPU:  return "WebGPU";
        case WGPUBackendType_Null:    return "Null";
        default:                      return "Unknown";
    }
}

const char* adapter_type_to_str(WGPUAdapterType t) {
    switch (t) {
        case WGPUAdapterType_DiscreteGPU:   return "DiscreteGPU";
        case WGPUAdapterType_IntegratedGPU: return "IntegratedGPU";
        case WGPUAdapterType_CPU:           return "SoftwareCPU";
        default:                            return "Unknown";
    }
}

int score_adapter(const WGPUAdapterInfo& info) {
    int device_score = 0;
    switch (info.adapterType) {
        case WGPUAdapterType_DiscreteGPU:   device_score = 100; break;
        case WGPUAdapterType_IntegratedGPU: device_score = 50;  break;
        case WGPUAdapterType_CPU:           device_score = 10;  break;
        default:                            device_score = 5;   break;
    }

    int backend_score = 0;
    switch (info.backendType) {
        case WGPUBackendType_D3D12:    backend_score = 10; break;
        case WGPUBackendType_Vulkan:   backend_score = 8;  break;
        case WGPUBackendType_Metal:    backend_score = 8;  break;
        case WGPUBackendType_OpenGL:   backend_score = 4;  break;
        case WGPUBackendType_OpenGLES: backend_score = 3;  break;
        default:                       backend_score = 1;  break;
    }

    return device_score + backend_score;
}

GpuTier classify_tier(const WGPUAdapterInfo& info, const WGPULimits& limits) {
    if (info.adapterType == WGPUAdapterType_CPU) {
        return GpuTier::SoftwareFallback;
    }

    const uint64_t min_storage_binding = 64ULL * 1024ULL * 1024ULL;
    bool has_compute_limits = (limits.maxComputeWorkgroupsPerDimension >= 256) &&
                              (limits.maxStorageBufferBindingSize >= min_storage_binding) &&
                              (limits.maxComputeInvocationsPerWorkgroup >= 64);

    if ((info.backendType == WGPUBackendType_D3D12 ||
         info.backendType == WGPUBackendType_Vulkan ||
         info.backendType == WGPUBackendType_Metal) &&
        has_compute_limits) {
        return GpuTier::FullGpuCompute;
    }

    if ((info.backendType == WGPUBackendType_OpenGL ||
         info.backendType == WGPUBackendType_OpenGLES) &&
        has_compute_limits &&
        info.adapterType == WGPUAdapterType_DiscreteGPU) {
        return GpuTier::FullGpuCompute;
    }

    return GpuTier::HybridGpuRender;
}

struct DeviceReqResult {
    bool done = false;
    WGPURequestDeviceStatus status = WGPURequestDeviceStatus_Error;
    WGPUDevice device = nullptr;
    std::string message;
};

struct AdapterReqResult {
    bool done = false;
    WGPURequestAdapterStatus status = WGPURequestAdapterStatus_Error;
    WGPUAdapter adapter = nullptr;
    std::string message;
};

struct BufferMapResult {
    bool done = false;
    WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
    std::string message;
};

void on_request_adapter(WGPURequestAdapterStatus status,
                        WGPUAdapter adapter,
                        WGPUStringView message,
                        void* userdata1,
                        void* /*userdata2*/) {
    auto* res = static_cast<AdapterReqResult*>(userdata1);
    res->status = status;
    res->adapter = adapter;
    res->message = from_wgpu_str(message);
    res->done = true;
}

void on_request_device(WGPURequestDeviceStatus status,
                       WGPUDevice device,
                       WGPUStringView message,
                       void* userdata1,
                       void* /*userdata2*/) {
    auto* res = static_cast<DeviceReqResult*>(userdata1);
    res->status = status;
    res->device = device;
    res->message = from_wgpu_str(message);
    res->done = true;
}

void on_uncaptured_error(WGPUDevice const* /*device*/,
                         WGPUErrorType type,
                         WGPUStringView message,
                         void* /*userdata1*/,
                         void* /*userdata2*/) {
    std::cerr << "[WGPU Uncaptured Error] type=" << static_cast<int>(type)
              << " msg=" << from_wgpu_str(message) << std::endl;
}

void on_device_lost(WGPUDevice const* /*device*/,
                    WGPUDeviceLostReason reason,
                    WGPUStringView message,
                    void* /*userdata1*/,
                    void* /*userdata2*/) {
    if (reason != WGPUDeviceLostReason_Destroyed) {
        std::cerr << "[WGPU Device Lost] reason=" << static_cast<int>(reason)
                  << " msg=" << from_wgpu_str(message) << std::endl;
    }
}

void on_buffer_map(WGPUMapAsyncStatus status,
                   WGPUStringView message,
                   void* userdata1,
                   void* /*userdata2*/) {
    auto* res = static_cast<BufferMapResult*>(userdata1);
    res->status = status;
    res->message = from_wgpu_str(message);
    res->done = true;
}

} // namespace

GpuContext::~GpuContext() {
    shutdown();
}

GpuBackendPref GpuContext::parse_backend_pref(const std::string& s) {
    std::string low;
    low.reserve(s.size());
    for (unsigned char c : s) {
        low.push_back(static_cast<char>(std::tolower(c)));
    }
    if (low == "dx12" || low == "d3d12") return GpuBackendPref::Dx12;
    if (low == "vulkan" || low == "vk") return GpuBackendPref::Vulkan;
    if (low == "gl" || low == "opengl" || low == "gles") return GpuBackendPref::OpenGL;
    return GpuBackendPref::Auto;
}

const char* GpuContext::tier_name(GpuTier t) {
    switch (t) {
        case GpuTier::FullGpuCompute:   return "FullGpuCompute";
        case GpuTier::HybridGpuRender:  return "HybridGpuRender";
        case GpuTier::SoftwareFallback: return "SoftwareFallback";
        default:                        return "Unknown";
    }
}

std::string GpuContext::short_label() const {
    if (!ready_) return "WGPU: Inactive";
    std::ostringstream oss;
    oss << summary_.name << " (" << summary_.backend_name << " / " << tier_name(summary_.tier) << ")";
    return oss.str();
}

bool GpuContext::init(GpuBackendPref pref) {
    shutdown();

    WGPUInstanceBackend backends = WGPUInstanceBackend_DX12 | WGPUInstanceBackend_Vulkan | WGPUInstanceBackend_GL;
    switch (pref) {
        case GpuBackendPref::Dx12:   backends = WGPUInstanceBackend_DX12; break;
        case GpuBackendPref::Vulkan: backends = WGPUInstanceBackend_Vulkan; break;
        case GpuBackendPref::OpenGL: backends = WGPUInstanceBackend_GL; break;
        case GpuBackendPref::Auto:
        default:
            backends = WGPUInstanceBackend_DX12 | WGPUInstanceBackend_Vulkan | WGPUInstanceBackend_GL;
            break;
    }

    WGPUInstanceExtras extras = {};
    extras.chain.next = nullptr;
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = backends;
    extras.flags = WGPUInstanceFlag_Empty;
    extras.dx12ShaderCompiler = WGPUDx12Compiler_Undefined;
    extras.gles3MinorVersion = WGPUGles3MinorVersion_Automatic;
    extras.glFenceBehaviour = WGPUGLFenceBehaviour_Normal;
    extras.dxcPath = WGPU_STRING_VIEW_INIT;
    extras.dxcMaxShaderModel = WGPUDxcMaxShaderModel_V6_0;
    extras.dx12PresentationSystem = WGPUDx12SwapchainKind_Undefined;
    extras.displayHandle.type = WGPUNativeDisplayHandleType_None;

    WGPUInstanceDescriptor inst_desc = WGPU_INSTANCE_DESCRIPTOR_INIT;
    inst_desc.nextInChain = &extras.chain;

    instance_ = wgpuCreateInstance(&inst_desc);
    if (!instance_) {
        std::cerr << "[GPU] Failed to create WGPUInstance" << std::endl;
        return false;
    }

    WGPUInstanceEnumerateAdapterOptions enum_opts = {};
    enum_opts.nextInChain = nullptr;
    enum_opts.backends = backends;

    size_t count = wgpuInstanceEnumerateAdapters(instance_, &enum_opts, nullptr);
    if (count > 0) {
        std::vector<WGPUAdapter> adapters(count, nullptr);
        wgpuInstanceEnumerateAdapters(instance_, &enum_opts, adapters.data());

        int best_idx = -1;
        int best_score = -1;
        for (size_t i = 0; i < count; ++i) {
            if (!adapters[i]) continue;
            WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
            if (wgpuAdapterGetInfo(adapters[i], &info) == WGPUStatus_Success) {
                int sc = score_adapter(info);
                if (sc > best_score) {
                    best_score = sc;
                    best_idx = static_cast<int>(i);
                }
                wgpuAdapterInfoFreeMembers(info);
            }
        }

        if (best_idx >= 0) {
            adapter_ = adapters[best_idx];
            adapters[best_idx] = nullptr;
        }
        for (WGPUAdapter a : adapters) {
            if (a) wgpuAdapterRelease(a);
        }
    }

    if (!adapter_) {
        WGPURequestAdapterOptions req_opts = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        req_opts.powerPreference = WGPUPowerPreference_HighPerformance;
        if (pref == GpuBackendPref::Dx12) req_opts.backendType = WGPUBackendType_D3D12;
        else if (pref == GpuBackendPref::Vulkan) req_opts.backendType = WGPUBackendType_Vulkan;
        else if (pref == GpuBackendPref::OpenGL) req_opts.backendType = WGPUBackendType_OpenGL;

        AdapterReqResult ares;
        WGPURequestAdapterCallbackInfo cb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = on_request_adapter;
        cb.userdata1 = &ares;

        wgpuInstanceRequestAdapter(instance_, &req_opts, cb);
        while (!ares.done) {
            wgpuInstanceProcessEvents(instance_);
        }
        if (ares.status != WGPURequestAdapterStatus_Success || !ares.adapter) {
            std::cerr << "[GPU] No compatible GPU adapter found (" << ares.message << ")" << std::endl;
            shutdown();
            return false;
        }
        adapter_ = ares.adapter;
    }

    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    wgpuAdapterGetInfo(adapter_, &info);

    WGPULimits adapter_limits = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter_, &adapter_limits);

    summary_.name = from_wgpu_str(info.device);
    if (summary_.name.empty()) summary_.name = from_wgpu_str(info.description);
    if (summary_.name.empty()) summary_.name = "Generic GPU";
    summary_.vendor = from_wgpu_str(info.vendor);
    summary_.backend_name = backend_to_str(info.backendType);
    summary_.device_type_name = adapter_type_to_str(info.adapterType);
    summary_.is_discrete = (info.adapterType == WGPUAdapterType_DiscreteGPU);
    summary_.is_integrated = (info.adapterType == WGPUAdapterType_IntegratedGPU);
    summary_.max_buffer_size = adapter_limits.maxBufferSize;
    summary_.max_storage_buffer_binding_size = adapter_limits.maxStorageBufferBindingSize;
    summary_.max_compute_workgroups_per_dim = adapter_limits.maxComputeWorkgroupsPerDimension;
    summary_.max_compute_invocations_per_workgroup = adapter_limits.maxComputeInvocationsPerWorkgroup;
    summary_.tier = classify_tier(info, adapter_limits);

    wgpuAdapterInfoFreeMembers(info);

    // Request safe device limits supported by this exact adapter (works on integrated & discrete GPUs)
    WGPUDeviceDescriptor dev_desc = WGPU_DEVICE_DESCRIPTOR_INIT;
    dev_desc.label = to_wgpu_str("SmoothVoxelEngine GPU Device");
    dev_desc.requiredLimits = &adapter_limits;
    dev_desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dev_desc.deviceLostCallbackInfo.callback = on_device_lost;
    dev_desc.uncapturedErrorCallbackInfo.callback = on_uncaptured_error;

    DeviceReqResult dres;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowProcessEvents;
    dcb.callback = on_request_device;
    dcb.userdata1 = &dres;

    wgpuAdapterRequestDevice(adapter_, &dev_desc, dcb);
    while (!dres.done) {
        wgpuInstanceProcessEvents(instance_);
    }

    if (dres.status != WGPURequestDeviceStatus_Success || !dres.device) {
        std::cerr << "[GPU] wgpuAdapterRequestDevice failed: " << dres.message << std::endl;
        shutdown();
        return false;
    }

    device_ = dres.device;
    queue_ = wgpuDeviceGetQueue(device_);
    if (!queue_) {
        std::cerr << "[GPU] wgpuDeviceGetQueue returned null" << std::endl;
        shutdown();
        return false;
    }

    ready_ = true;
    std::cout << "[GPU] wgpu-native active: " << summary_.name
              << " | Backend: " << summary_.backend_name
              << " | Type: " << summary_.device_type_name
              << " | Tier: " << tier_name(summary_.tier) << std::endl;
    return true;
}

void GpuContext::shutdown() {
    ready_ = false;
    if (queue_) {
        wgpuQueueRelease(queue_);
        queue_ = nullptr;
    }
    if (device_) {
        wgpuDeviceRelease(device_);
        device_ = nullptr;
    }
    if (adapter_) {
        wgpuAdapterRelease(adapter_);
        adapter_ = nullptr;
    }
    if (instance_) {
        wgpuInstanceRelease(instance_);
        instance_ = nullptr;
    }
}

bool GpuContext::run_compute_selftest(std::string& out_report) const {
    if (!ready_ || !device_ || !queue_) {
        out_report = "GpuContext not initialized";
        return false;
    }

    constexpr uint32_t kCount = 256;
    constexpr uint64_t kBytes = kCount * sizeof(uint32_t);

    const char* wgsl_code = R"(
@group(0) @binding(0) var<storage, read_write> data: array<u32>;

@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    let idx = id.x;
    if (idx < arrayLength(&data)) {
        data[idx] = data[idx] * 2u + 7u;
    }
}
)";

    WGPUShaderSourceWGSL wgsl_src = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl_src.code = to_wgpu_str(wgsl_code);

    WGPUShaderModuleDescriptor sm_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm_desc.nextInChain = &wgsl_src.chain;
    sm_desc.label = to_wgpu_str("SelfTest Compute Shader");
    WGPUShaderModule sm = wgpuDeviceCreateShaderModule(device_, &sm_desc);
    if (!sm) {
        out_report = "Failed to create WGSL compute shader module";
        return false;
    }

    WGPUBindGroupLayoutEntry bgl_entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    bgl_entry.binding = 0;
    bgl_entry.visibility = WGPUShaderStage_Compute;
    bgl_entry.buffer.type = WGPUBufferBindingType_Storage;
    bgl_entry.buffer.minBindingSize = kBytes;

    WGPUBindGroupLayoutDescriptor bgl_desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    bgl_desc.label = to_wgpu_str("SelfTest BGL");
    bgl_desc.entryCount = 1;
    bgl_desc.entries = &bgl_entry;
    WGPUBindGroupLayout bgl = wgpuDeviceCreateBindGroupLayout(device_, &bgl_desc);

    WGPUPipelineLayoutDescriptor pl_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pl_desc.label = to_wgpu_str("SelfTest PL");
    pl_desc.bindGroupLayoutCount = 1;
    pl_desc.bindGroupLayouts = &bgl;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device_, &pl_desc);

    WGPUComputePipelineDescriptor cp_desc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cp_desc.label = to_wgpu_str("SelfTest Compute Pipeline");
    cp_desc.layout = pl;
    cp_desc.compute.module = sm;
    cp_desc.compute.entryPoint = to_wgpu_str("main");
    WGPUComputePipeline cp = wgpuDeviceCreateComputePipeline(device_, &cp_desc);

    if (!cp) {
        wgpuPipelineLayoutRelease(pl);
        wgpuBindGroupLayoutRelease(bgl);
        wgpuShaderModuleRelease(sm);
        out_report = "Failed to create compute pipeline";
        return false;
    }

    std::vector<uint32_t> input(kCount);
    for (uint32_t i = 0; i < kCount; ++i) input[i] = i;

    WGPUBufferDescriptor storage_desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    storage_desc.label = to_wgpu_str("SelfTest Storage");
    storage_desc.size = kBytes;
    storage_desc.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
    WGPUBuffer storage_buf = wgpuDeviceCreateBuffer(device_, &storage_desc);

    WGPUBufferDescriptor readback_desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    readback_desc.label = to_wgpu_str("SelfTest Readback");
    readback_desc.size = kBytes;
    readback_desc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
    WGPUBuffer readback_buf = wgpuDeviceCreateBuffer(device_, &readback_desc);

    wgpuQueueWriteBuffer(queue_, storage_buf, 0, input.data(), kBytes);

    WGPUBindGroupEntry bg_entry = WGPU_BIND_GROUP_ENTRY_INIT;
    bg_entry.binding = 0;
    bg_entry.buffer = storage_buf;
    bg_entry.offset = 0;
    bg_entry.size = kBytes;

    WGPUBindGroupDescriptor bg_desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bg_desc.label = to_wgpu_str("SelfTest BG");
    bg_desc.layout = bgl;
    bg_desc.entryCount = 1;
    bg_desc.entries = &bg_entry;
    WGPUBindGroup bg = wgpuDeviceCreateBindGroup(device_, &bg_desc);

    WGPUCommandEncoderDescriptor enc_desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(device_, &enc_desc);

    WGPUComputePassDescriptor pass_desc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    WGPUComputePassEncoder cpass = wgpuCommandEncoderBeginComputePass(enc, &pass_desc);
    wgpuComputePassEncoderSetPipeline(cpass, cp);
    wgpuComputePassEncoderSetBindGroup(cpass, 0, bg, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(cpass, 4, 1, 1);
    wgpuComputePassEncoderEnd(cpass);
    wgpuComputePassEncoderRelease(cpass);

    wgpuCommandEncoderCopyBufferToBuffer(enc, storage_buf, 0, readback_buf, 0, kBytes);

    WGPUCommandBufferDescriptor cb_desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, &cb_desc);
    wgpuCommandEncoderRelease(enc);

    wgpuQueueSubmit(queue_, 1, &cmd);
    wgpuCommandBufferRelease(cmd);

    BufferMapResult map_res;
    WGPUBufferMapCallbackInfo map_cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    map_cb.mode = WGPUCallbackMode_AllowProcessEvents;
    map_cb.callback = on_buffer_map;
    map_cb.userdata1 = &map_res;

    wgpuBufferMapAsync(readback_buf, WGPUMapMode_Read, 0, kBytes, map_cb);
    while (!map_res.done) {
        wgpuDevicePoll(device_, WGPU_TRUE, nullptr);
        wgpuInstanceProcessEvents(instance_);
    }

    bool ok = false;
    if (map_res.status == WGPUMapAsyncStatus_Success) {
        const auto* out_ptr = static_cast<const uint32_t*>(wgpuBufferGetConstMappedRange(readback_buf, 0, kBytes));
        if (out_ptr) {
            uint32_t mismatches = 0;
            for (uint32_t i = 0; i < kCount; ++i) {
                if (out_ptr[i] != (i * 2u + 7u)) {
                    ++mismatches;
                }
            }
            if (mismatches == 0) {
                ok = true;
                std::ostringstream oss;
                oss << "PASS: verified " << kCount << "/" << kCount
                    << " compute elements on " << summary_.name
                    << " (" << summary_.backend_name << ", " << tier_name(summary_.tier) << ")";
                out_report = oss.str();
            } else {
                out_report = "FAIL: compute output mismatch count=" + std::to_string(mismatches);
            }
        } else {
            out_report = "FAIL: getConstMappedRange returned null";
        }
        wgpuBufferUnmap(readback_buf);
    } else {
        out_report = "FAIL: bufferMapAsync failed: " + map_res.message;
    }

    wgpuBindGroupRelease(bg);
    wgpuBufferRelease(readback_buf);
    wgpuBufferRelease(storage_buf);
    wgpuComputePipelineRelease(cp);
    wgpuPipelineLayoutRelease(pl);
    wgpuBindGroupLayoutRelease(bgl);
    wgpuShaderModuleRelease(sm);
    return ok;
}
