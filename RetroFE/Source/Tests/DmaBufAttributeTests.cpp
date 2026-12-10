#include "../Video/DmaBufImport.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <vector>

static std::atomic<std::size_t> allocations{0};
void* operator new(std::size_t size) {
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

static void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class Attributes>
static void build(Attributes& attrs, int planes, uint64_t modifier, bool yuv, bool chromaX, bool chromaY) {
    attrs = {1,1920,2,1080,3,0x3231564e};
    for (int plane = 0; plane < planes; ++plane) {
        attrs.insert(attrs.end(), {10+plane,plane+3,20+plane,plane*4096,30+plane,2048});
        appendDmaBufModifierAttributes(attrs,40+plane,50+plane,modifier);
    }
    if (yuv) attrs.insert(attrs.end(), {60,1,61,0});
    if (chromaX) attrs.insert(attrs.end(), {62,1});
    if (chromaY) attrs.insert(attrs.end(), {63,0});
    attrs.push_back(0x3038); // EGL_NONE
}

int main() {
    try {
        std::size_t cases = 0;
        for (int planes = 1; planes <= 4; ++planes)
            for (auto modifier : {kDmaBufImplicitModifier,uint64_t(0),uint64_t(0x0700000000000004ULL)})
                for (bool yuv : {false,true})
                    for (bool x : {false,true})
                        for (bool y : {false,true}) {
                            std::vector<int> reference;
                            build(reference,planes,modifier,yuv,x,y);
                            const auto before = allocations.load(std::memory_order_relaxed);
                            DmaBufAttributeList<int> fixed;
                            build(fixed,planes,modifier,yuv,x,y);
                            const auto after = allocations.load(std::memory_order_relaxed);
                            require(before == after, "fixed attribute construction allocated");
                            require(fixed.size()==reference.size() &&
                                std::equal(reference.begin(),reference.end(),fixed.data()),
                                "fixed list differs from vector reference");
                            ++cases;
                        }
        DmaBufAttributeList<int> full;
        build(full,4,0x0700000000000004ULL,true,true,true);
        require(full.size()==kDmaBufAttributeCapacity && full.size()==55, "maximum list is not 55 values");
        bool overflow = false;
        try { full.push_back(123); } catch (const std::length_error&) { overflow = true; }
        require(overflow && full.size()==55 && full.data()[54]==0x3038, "overflow corrupted the list");
        full = {1,2};
        require(full.size()==2 && full.data()[0]==1 && full.data()[1]==2, "assignment did not reset list");
        bool nonAppend = false;
        try { full.insert(full.data(), {3,4}); } catch (const std::logic_error&) { nonAppend = true; }
        require(nonAppend && full.size()==2, "non-append insert was accepted");
        std::cout << cases << " attribute combinations match; zero allocations; capacity and overflow checks pass\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
