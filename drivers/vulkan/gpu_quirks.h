// What the Vulkan front must do differently for some GPUs. The choice is made once from the kernel driver's
// name of the GPU and never changes, so callers ask for a behaviour instead of testing the GPU themselves.
#pragma once
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

// The GPUs the front has its own rules for. Anything else is left to Turnip as it is.
enum class GpuModel {
    Other,      // no adjustments
    Adreno640,  // Snapdragon 855/855+ on old KGSL kernels: see GpuQuirks
};

// One field per behaviour rather than per GPU.
struct GpuQuirks {
    // Draw from system memory without UBWC: Turnip is loaded with TU_DEBUG=sysmem,noubwc.
    bool turnipSystemMemory;
    // Offer the HPS blur effects (frosted glass) to HarmonyOS.
    bool hpsBlur;
};

// Model names the KGSL driver reports: "Adreno640", "Adreno640v2", also "Adreno 640".
inline GpuModel ParseKgslGpuModel(const char* name)
{
    static constexpr char kPrefix[] = "Adreno";
    if (name == nullptr || strncmp(name, kPrefix, sizeof(kPrefix) - 1) != 0) return GpuModel::Other;
    const char* p = name + sizeof(kPrefix) - 1;
    while (*p == ' ' || *p == '\t') ++p;
    if (strncmp(p, "640", 3) != 0) return GpuModel::Other;
    // "640v2" is still an Adreno 640; another digit would be another model.
    return (p[3] >= '0' && p[3] <= '9') ? GpuModel::Other : GpuModel::Adreno640;
}

inline GpuQuirks QuirksForGpu(GpuModel model)
{
    switch (model) {
        // On old KGSL kernels (Linux 4.14, e.g. Snapdragon 855 phones) Turnip's tiled, UBWC-compressed memory
        // raised zero-address page faults in render_service and the HPS blur path was unstable; the kernel
        // could crash once the home screen was shown (#31).
        case GpuModel::Adreno640:
            return GpuQuirks{ /*turnipSystemMemory=*/true, /*hpsBlur=*/false };
        case GpuModel::Other:
        default:
            return GpuQuirks{ /*turnipSystemMemory=*/false, /*hpsBlur=*/true };
    }
}

// The chip ID the KGSL driver reports: core, major, minor and patch, one byte each. Only the known Adreno 640
// revisions are listed, so an unknown 6.4.0 chip keeps the default behaviour.
inline GpuModel ParseKgslChipId(uint32_t chip)
{
    switch (chip) {
        case 0x06040000u:  // Adreno640v1
        case 0x06040001u:  // Adreno640v2
            return GpuModel::Adreno640;
        default:
            return GpuModel::Other;
    }
}

// A guest may expose /dev/kgsl-3d0 without the corresponding sysfs tree.
inline GpuModel KgslDeviceModel()
{
    struct Info {
        uint32_t device, chip, mmu;
        unsigned long gmem;
        uint32_t gpu;
        size_t bytes;
    } info = {};
    struct Property { uint32_t type; void* value; size_t size; };
    Property prop = {1, &info, sizeof(info)}; // KGSL_PROP_DEVICE_INFO
    const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return GpuModel::Other;
    int r;
    do r = ioctl(fd, _IOWR(9, 2, Property), &prop); while (r < 0 && errno == EINTR);
    close(fd);
    return r == 0 ? ParseKgslChipId(info.chip) : GpuModel::Other;
}

inline const GpuQuirks& ThisGpuQuirks()
{
    static const GpuQuirks quirks = [] {
        char name[64] = {};
        const int fd = open("/sys/class/kgsl/kgsl-3d0/gpu_model", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return QuirksForGpu(KgslDeviceModel());
        const ssize_t n = read(fd, name, sizeof(name) - 1);
        close(fd);
        return n > 0 ? QuirksForGpu(ParseKgslGpuModel(name)) : QuirksForGpu(KgslDeviceModel());
    }();
    return quirks;
}
