// SPDX-License-Identifier: GPL-3.0-or-later
#include "PerformanceMonitor.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#else
#ifdef __linux__
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>
#endif
#endif

namespace {
using Clock = std::chrono::steady_clock;
double percent(uint64_t delta, double total) {
    return total > 0 ? std::clamp(100.0 * delta / total, 0.0, 100.0) : -1;
}
struct Counters { uint64_t total = 0, idle = 0, process = 0; bool valid = false; };
Counters cpu() {
    Counters c;
#ifdef _WIN32
    auto ticks = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    FILETIME idle, kernel, user, created, exited, pk, pu;
    if (GetSystemTimes(&idle, &kernel, &user) &&
        GetProcessTimes(GetCurrentProcess(), &created, &exited, &pk, &pu)) {
        c.total = ticks(kernel) + ticks(user); c.idle = ticks(idle);
        c.process = ticks(pk) + ticks(pu); c.valid = true;
    }
#elif defined(__linux__)
    std::ifstream in("/proc/stat");
    std::string line, label;
    if (std::getline(in, line)) {
        std::istringstream row(line); row >> label;
        uint64_t value; int field = 0;
        // Guest times are already included in user/nice.
        while (field < 8 && row >> value) {
            c.total += value;
            if (field == 3 || field == 4) c.idle += value;
            ++field;
        }
        struct rusage usage{};
        const long hz = sysconf(_SC_CLK_TCK);
        if (label == "cpu" && field == 8 && hz > 0 && getrusage(RUSAGE_SELF, &usage) == 0) {
            const double seconds = usage.ru_utime.tv_sec + usage.ru_stime.tv_sec +
                (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
            c.process = static_cast<uint64_t>(seconds * hz); c.valid = true;
        }
    }
#endif
    return c;
}
#ifdef _WIN32
// English counter names avoid dependencies on the Windows display language.
class Gpu {
    HMODULE dll_ = LoadLibraryW(L"pdh.dll");
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    decltype(&PdhOpenQueryW) open_ = nullptr;
    decltype(&PdhAddEnglishCounterW) add_ = nullptr;
    decltype(&PdhCollectQueryData) collect_ = nullptr;
    decltype(&PdhGetFormattedCounterArrayW) array_ = nullptr;
    decltype(&PdhCloseQuery) close_ = nullptr;
public:
    Gpu() {
        if (!dll_) return;
        open_ = reinterpret_cast<decltype(open_)>(GetProcAddress(dll_, "PdhOpenQueryW"));
        add_ = reinterpret_cast<decltype(add_)>(GetProcAddress(dll_, "PdhAddEnglishCounterW"));
        collect_ = reinterpret_cast<decltype(collect_)>(GetProcAddress(dll_, "PdhCollectQueryData"));
        array_ = reinterpret_cast<decltype(array_)>(GetProcAddress(dll_, "PdhGetFormattedCounterArrayW"));
        close_ = reinterpret_cast<decltype(close_)>(GetProcAddress(dll_, "PdhCloseQuery"));
        if (!open_ || !add_ || !collect_ || !array_ || !close_) return;
        if (open_(nullptr, 0, &query_) == ERROR_SUCCESS &&
            add_(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) == ERROR_SUCCESS)
            collect_(query_);
    }
    ~Gpu() { if (query_ && close_) close_(query_); if (dll_) FreeLibrary(dll_); }
    double sample(bool& system, double) {
        system = false;
        if (!counter_ || collect_(query_) != ERROR_SUCCESS) return -1;
        DWORD bytes = 0, count = 0;
        if (array_(counter_, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != PDH_MORE_DATA ||
            bytes > 16 * 1024 * 1024) return -1;
        std::vector<unsigned char> buffer(bytes);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (array_(counter_, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) return -1;
        const auto prefix = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
        double result = -1;
        for (DWORD i = 0; i < count; ++i) {
            const auto& item = items[i];
            if (item.szName && std::wstring(item.szName).find(prefix) == 0 &&
                (item.FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || item.FmtValue.CStatus == PDH_CSTATUS_NEW_DATA))
                result = std::max(result, std::clamp(item.FmtValue.doubleValue, 0.0, 100.0));
        }
        return result;
    }
};
#elif defined(__linux__)
class Gpu {
    std::map<std::string, uint64_t> previous_;
    void* nvml_ = nullptr;
    using Init = int(*)(); using Shutdown = int(*)();
    using Handle = int(*)(const char*, void**);
    struct Utilization { unsigned gpu, memory; };
    using Util = int(*)(void*, Utilization*);
    Handle handle_ = nullptr; Util util_ = nullptr; Shutdown shutdown_ = nullptr;
public:
    Gpu() {
        nvml_ = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!nvml_) return;
        auto init = reinterpret_cast<Init>(dlsym(nvml_, "nvmlInit_v2"));
        shutdown_ = reinterpret_cast<Shutdown>(dlsym(nvml_, "nvmlShutdown"));
        handle_ = reinterpret_cast<Handle>(dlsym(nvml_, "nvmlDeviceGetHandleByPciBusId_v2"));
        util_ = reinterpret_cast<Util>(dlsym(nvml_, "nvmlDeviceGetUtilizationRates"));
        if (!init || !shutdown_ || !handle_ || !util_ || init() != 0) {
            dlclose(nvml_); nvml_ = nullptr; handle_ = nullptr;
        }
    }
    ~Gpu() { if (nvml_) { shutdown_(); dlclose(nvml_); } }
    double sample(bool& system, double elapsedNs) {
        std::map<std::string, uint64_t> current;
        std::set<std::string> seen, nvidiaPci;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fdinfo", ec)) {
            std::ifstream in(entry.path());
            std::string line, driver, client, pci;
            std::map<std::string, uint64_t> engines;
            while (std::getline(in, line)) {
                const auto colon = line.find(':');
                if (colon == std::string::npos) continue;
                const auto key = line.substr(0, colon);
                std::istringstream value(line.substr(colon + 1));
                if (key == "drm-driver") value >> driver;
                else if (key == "drm-client-id") value >> client;
                else if (key == "drm-pdev") value >> pci;
                else if (key.rfind("drm-engine-", 0) == 0 && key != "drm-engine-cpu") {
                    uint64_t ns; std::string unit;
                    if (value >> ns >> unit && unit == "ns") engines[key] = ns;
                }
            }
            if (driver == "nvidia" && !pci.empty()) nvidiaPci.insert(pci);
            if (client.empty()) continue;
            const std::string device = driver + ":" + pci;
            // dup() descriptors share a DRM client: never count them twice.
            if (!seen.insert(device + ":" + client).second) continue;
            for (const auto& [engine, ns] : engines)
                current[device + ":" + client + ":" + engine] = ns;
        }
        std::map<std::string, uint64_t> deltas;
        for (const auto& [key, ns] : current) {
            const auto old = previous_.find(key);
            if (old != previous_.end() && ns >= old->second) {
                // Combine clients on the same device/engine, not different engines.
                const auto end = key.rfind(':');
                const auto client = key.rfind(':', end - 1);
                deltas[key.substr(0, client) + key.substr(end)] += ns - old->second;
            }
        }
        previous_ = std::move(current);
        double result = -1;
        for (const auto& [key, ns] : deltas) result = std::max(result, percent(ns, elapsedNs));
        system = false;
        if (result >= 0) return result;
        // Proprietary NVIDIA may not export engine times. Only query devices
        // actually opened by this process, never an arbitrary GPU in the machine.
        for (const auto& pci : nvidiaPci) {
            void* device = nullptr; Utilization usage{};
            if (handle_ && handle_(pci.c_str(), &device) == 0 && util_(device, &usage) == 0) {
                result = std::max(result, double(usage.gpu)); system = true;
            }
        }
        return result;
    }
};
#else
struct Gpu { double sample(bool&, double) { return -1; } };
#endif
}

PerformanceMonitor::~PerformanceMonitor() {
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}
void PerformanceMonitor::setEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (enabled_ == enabled) return;
    enabled_ = enabled; ++generation_; sample_ = {};
    if (enabled && !worker_.joinable()) worker_ = std::thread(&PerformanceMonitor::run, this);
    wake_.notify_one();
}
PerformanceMonitor::Sample PerformanceMonitor::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sample_;
}
void PerformanceMonitor::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        wake_.wait(lock, [&] { return stopping_ || enabled_; });
        if (stopping_) break;
        const auto generation = generation_;
        lock.unlock();
        // Recreate baselines/counters on each enable; no suspended-time averages.
        auto gpu = std::make_unique<Gpu>();
        auto previous = cpu(); auto then = Clock::now();
        bool ignored = false;
        try { gpu->sample(ignored, 0); }
        catch (const std::filesystem::filesystem_error&) {}
        lock.lock();
        while (enabled_ && !stopping_ && generation == generation_) {
            if (wake_.wait_for(lock, std::chrono::seconds(1), [&] { return stopping_ || !enabled_ || generation != generation_; })) break;
            lock.unlock();
            Sample next;
            const auto now = Clock::now(); const auto current = cpu();
            if (previous.valid && current.valid && current.total > previous.total &&
                current.idle >= previous.idle && current.process >= previous.process) {
                const auto total = current.total - previous.total;
                const auto idle = current.idle - previous.idle;
                next.cpuSystem = percent(total - std::min(total, idle), double(total));
                next.cpuApp = percent(current.process - previous.process, double(total));
            }
            try {
                next.gpu = gpu->sample(next.gpuSystem,
                    std::chrono::duration<double, std::nano>(now - then).count());
            } catch (const std::filesystem::filesystem_error&) {
                next.gpu = -1;
            }
            previous = current; then = now;
            lock.lock();
            if (enabled_ && generation == generation_) sample_ = next;
        }
        lock.unlock();
        // OS counter handles are released without holding the UI snapshot lock.
        gpu.reset();
        lock.lock();
    }
}
