#pragma once
#include <cstdint>
#include <string>

struct WGPUInstanceImpl;
struct WGPUAdapterImpl;
struct WGPUDeviceImpl;
struct WGPUQueueImpl;

using WGPUInstance = WGPUInstanceImpl*;
using WGPUAdapter  = WGPUAdapterImpl*;
using WGPUDevice   = WGPUDeviceImpl*;
using WGPUQueue    = WGPUQueueImpl*;

enum class GpuBackendPref {
    Auto,
    Dx12,
    Vulkan,
    OpenGL
};

enum class GpuTier {
    FullGpuCompute,
    HybridGpuRender,
    SoftwareFallback
};

struct GpuAdapterSummary {
    std::string name;
    std::string vendor;
    std::string backend_name;
    std::string device_type_name;
    GpuTier tier = GpuTier::HybridGpuRender;
    bool is_discrete = false;
    bool is_integrated = false;
    uint64_t max_buffer_size = 0;
    uint64_t max_storage_buffer_binding_size = 0;
    uint32_t max_compute_workgroups_per_dim = 0;
    uint32_t max_compute_invocations_per_workgroup = 0;
};

class GpuContext {
public:
    GpuContext() = default;
    ~GpuContext();

    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;

    bool init(GpuBackendPref pref = GpuBackendPref::Auto);
    void shutdown();

    bool is_ready() const { return ready_; }
    const GpuAdapterSummary& summary() const { return summary_; }
    std::string short_label() const;

    bool run_compute_selftest(std::string& out_report) const;

    static GpuBackendPref parse_backend_pref(const std::string& s);
    static const char* tier_name(GpuTier t);

    WGPUInstance instance() const { return instance_; }
    WGPUAdapter adapter() const { return adapter_; }
    WGPUDevice device() const { return device_; }
    WGPUQueue queue() const { return queue_; }

private:
    bool ready_ = false;
    WGPUInstance instance_ = nullptr;
    WGPUAdapter adapter_ = nullptr;
    WGPUDevice device_ = nullptr;
    WGPUQueue queue_ = nullptr;
    GpuAdapterSummary summary_;
};
