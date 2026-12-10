// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

// Percentages use 0..100, CPU normalized over all logical processors.
// GPU is the busiest engine, not a sum of potentially overlapping engines.
class PerformanceMonitor {
public:
    struct Sample {
        double cpuSystem = -1, cpuApp = -1, gpu = -1;
        bool gpuSystem = false;
    };
    PerformanceMonitor() = default;
    ~PerformanceMonitor();
    PerformanceMonitor(const PerformanceMonitor&) = delete;
    PerformanceMonitor& operator=(const PerformanceMonitor&) = delete;
    void setEnabled(bool enabled);
    Sample snapshot() const;
private:
    void run();
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::thread worker_;
    bool enabled_ = false, stopping_ = false;
    unsigned generation_ = 0;
    Sample sample_;
};
