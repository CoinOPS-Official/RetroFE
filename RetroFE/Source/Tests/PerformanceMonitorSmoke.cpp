// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Utility/PerformanceMonitor.h"
#include <SDL3/SDL.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
int main() {
    PerformanceMonitor monitor;
    auto check = [](double p) { return p == -1 || (std::isfinite(p) && p >= 0 && p <= 100); };
    if (monitor.snapshot().cpuSystem != -1) return 1;
    SDL_Init(SDL_INIT_VIDEO);
    auto* window = SDL_CreateWindow("Overlay counters", 640, 480, 0);
    auto* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    monitor.setEnabled(true);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < until) {
        if (renderer) {
            SDL_SetRenderDrawColor(renderer, 40, 80, 120, 255);
            SDL_RenderClear(renderer); SDL_RenderPresent(renderer);
            SDL_Event e; while (SDL_PollEvent(&e)) {}
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    auto s = monitor.snapshot();
    std::printf("cpu_system=%.2f cpu_app=%.2f gpu=%.2f scope=%s renderer=%s\n",
        s.cpuSystem, s.cpuApp, s.gpu, s.gpuSystem ? "system" : "app",
        renderer ? SDL_GetRendererName(renderer) : "none");
    if (!check(s.cpuSystem) || !check(s.cpuApp) || !check(s.gpu)) return 2;
#if defined(_WIN32) || defined(__linux__)
    if (s.cpuSystem < 0 || s.cpuApp < 0) return 3;
#endif
    monitor.setEnabled(false);
    if (monitor.snapshot().gpu != -1 || monitor.snapshot().cpuApp != -1) return 4;
    monitor.setEnabled(true); monitor.setEnabled(false); monitor.setEnabled(true);
    if (monitor.snapshot().cpuSystem != -1) return 5;
    monitor.setEnabled(false);
    SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); SDL_Quit();
    return 0;
}
