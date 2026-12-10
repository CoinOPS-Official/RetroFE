#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <vector>

// Maximum EGL DMA-BUF import list: six base values, four planes with ten
// values each, four colour hints, four chroma hints, and EGL_NONE.
constexpr std::size_t kDmaBufAttributeCapacity = 6 + 4 * 10 + 4 + 4 + 1;

// Append-only vector-compatible storage, owned by a single frame. All valid
// attribute construction stays on the stack; capacity errors cannot overrun it.
template<class Attribute>
class DmaBufAttributeList {
public:
    DmaBufAttributeList& operator=(std::initializer_list<Attribute> values) {
        if (values.size() > storage_.size())
            throw std::length_error("DMA-BUF attribute capacity exceeded");
        size_ = 0;
        insert(end(), values);
        return *this;
    }
    void insert(const Attribute* position, std::initializer_list<Attribute> values) {
        if (position != end())
            throw std::logic_error("DMA-BUF attributes are append-only");
        if (values.size() > storage_.size() - size_)
            throw std::length_error("DMA-BUF attribute capacity exceeded");
        std::copy(values.begin(), values.end(), storage_.data() + size_);
        size_ += values.size();
    }
    void push_back(Attribute value) {
        if (size_ == storage_.size())
            throw std::length_error("DMA-BUF attribute capacity exceeded");
        storage_[size_++] = value;
    }
    Attribute* data() { return storage_.data(); }
    const Attribute* data() const { return storage_.data(); }
    Attribute* end() { return storage_.data() + size_; }
    const Attribute* end() const { return storage_.data() + size_; }
    std::size_t size() const { return size_; }
private:
    std::array<Attribute, kDmaBufAttributeCapacity> storage_;
    std::size_t size_ = 0;
};

// DRM_FORMAT_MOD_INVALID means implicit layout, not linear or corrupt storage.
// Keep this platform-neutral so the import policy is also tested on Windows.
constexpr uint64_t kDmaBufImplicitModifier = (uint64_t(1) << 56) - 1;

template<class Attribute, class Attributes>
inline void appendDmaBufModifierAttributes(Attributes& attrs,
    Attribute low, Attribute high, uint64_t modifier)
{
    // EGL_EXT_image_dma_buf_import: omit BOTH halves for implicit imports.
    // Never strip an explicit modifier or silently substitute LINEAR (zero).
    if (modifier != kDmaBufImplicitModifier)
        attrs.insert(attrs.end(), {low, static_cast<Attribute>(modifier & 0xffffffffu),
                                  high, static_cast<Attribute>(modifier >> 32)});
}

template<class Query>
inline bool supportsDmaBufImport(uint64_t modifier, int planes,
    bool modifierExtension, Query query)
{
    // The base extension has three planes; plane 3 requires the modifier extension.
    if (planes > 3 && !modifierExtension) return false;
    // Implicit layouts are validated by eglCreateImage, not explicit enumeration.
    if (modifier == kDmaBufImplicitModifier) return true;
    return modifierExtension && query();
}
