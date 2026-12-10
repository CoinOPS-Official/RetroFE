/* This file is part of RetroFE.
 *
 * RetroFE is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * RetroFE is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#include "Text.h"
#include "../Font.h"
#include "../TextEngineAtlas.h"
#include "../../SDL.h"
#include <algorithm>
#include <cmath>

Text::Text(const std::string& text, Page& p, FontManager* font, int monitor)
    : Component(p), textData_(text), fontInst_(font) {
    baseViewInfo.Monitor = monitor;
    baseViewInfo.Layout = page.getCurrentLayout();
}

Text::~Text() { Component::freeGraphicsMemory(); }

void Text::deInitializeFonts() { measurements_.clear(); fontInst_->deInitialize(); }
void Text::initializeFonts() { measurements_.clear(); fontInst_->initialize(); }

void Text::setText(const std::string& text, int id) {
    if (getId() == id && textData_ != text) textData_ = text;
}

const std::string& Text::getText() const { return textData_; }

void Text::draw() {
    Component::draw();
    FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
    if (!font || textData_.empty()) return;

    const float effectiveFontSize = baseViewInfo.FontSize > 0
        ? baseViewInfo.FontSize : static_cast<float>(font->getMaxFontSize());
    const auto* mip = font->getMipLevelForSize(std::ceil(effectiveFontSize));
    if (!mip || mip->fontSize <= 0) return;
    auto* engine = font->getTextEngineAtlas(mip);
    if (!engine) return;

    const float scale = effectiveFontSize / mip->fontSize;
    ViewInfo measured;
    if (!contentView(baseViewInfo, measured)) return;
    const float maxW = baseViewInfo.Width < baseViewInfo.MaxWidth && baseViewInfo.Width > 0
        ? baseViewInfo.Width : baseViewInfo.MaxWidth;
    const float xOrigin = measured.XRelativeToOrigin();
    const float yOrigin = measured.YRelativeToOrigin();
    const int layoutW = page.getLayoutWidthByMonitor(baseViewInfo.Monitor);
    const int layoutH = page.getLayoutHeightByMonitor(baseViewInfo.Monitor);
    SDL_FRect clip{xOrigin, 0, maxW, static_cast<float>(layoutH)};
    const SDL_FRect* clipPtr = maxW > 0 && measurements_.back().width > maxW ? &clip : nullptr;
    engine->drawTransformed(textData_, xOrigin, yOrigin, scale,
        baseViewInfo.textColor, baseViewInfo, layoutW, layoutH, clipPtr);
}

bool Text::contentView(const ViewInfo& style, ViewInfo& measured) {
    FontManager* font = style.font ? style.font : fontInst_;
    if (!font) return false;
    const float size = style.FontSize > 0 ? style.FontSize : static_cast<float>(font->getMaxFontSize());
    if (measuredText_ != textData_) {
        measurements_.clear();
        measuredText_ = textData_;
    }
    auto found = std::find_if(measurements_.begin(), measurements_.end(), [&](const Measurement& m) {
        return m.font == font && m.size == size && m.tracking == style.LetterSpacing;
    });
    if (found == measurements_.end()) {
        const auto* mip = font->getMipLevelForSize(std::ceil(size));
        if (!mip || mip->fontSize <= 0) return false;
        auto* engine = font->getTextEngineAtlas(mip);
        float width = 0;
        const float scale = size / mip->fontSize;
        if (!engine || !engine->measure(textData_, scale, width, false, style.LetterSpacing)) return false;
        // Animated font sizes must not grow this component's cache indefinitely.
        if (measurements_.size() >= 16) measurements_.erase(measurements_.begin());
        measurements_.push_back({font, size, style.LetterSpacing, width,
            (mip->height + 2 * mip->outlinePx) * scale});
    } else if (found + 1 != measurements_.end()) {
        const Measurement value = *found;
        measurements_.erase(found);
        measurements_.push_back(value);
    }
    const auto& m = measurements_.back();
    measured = style;
    const float maxW = style.Width < style.MaxWidth && style.Width > 0 ? style.Width : style.MaxWidth;
    measured.Width = maxW > 0 ? std::min(m.width, maxW) : m.width;
    measured.Height = m.height;
    return true;
}

bool Text::getContentDimensions(const ViewInfo& style, float& width, float& height) {
    ViewInfo measured;
    if (!contentView(style, measured)) return false;
    width = measured.ScaledWidth();
    height = measured.ScaledHeight();
    return std::isfinite(width) && std::isfinite(height) && width >= 0 && height > 0;
}

bool Text::recycleAsText(const std::string& newText) {
    Component::freeGraphicsMemory();
    textData_ = newText;
    baseViewInfo.ImageWidth = 0;
    baseViewInfo.ImageHeight = 0;
    return true;
}
