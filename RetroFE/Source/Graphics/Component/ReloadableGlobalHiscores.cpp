/* This file is part of RetroFE.
 *
 * RetroFE is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * RetroFE is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with RetroFE.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "ReloadableGlobalHiscores.h"
#include "../ViewInfo.h"
#include "../../Database/Configuration.h"
#include "../../Database/GlobalOpts.h"
#include "../../Database/GlobalHiScores.h"
#include "../../Utility/Log.h"
#include "../../Utility/Utils.h"
#include "../../SDL.h"
#include <SDL3_image/SDL_image.h>
#include "../Font.h"
#include "../GeometryBatch.h"
#include "../TextEngineAtlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {
    bool readPngDimensions(const std::string& path, int& outW, int& outH) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        unsigned char buf[24]{};
        f.read(reinterpret_cast<char*>(buf), sizeof(buf));
        if (f.gcount() != sizeof(buf)) return false;
        static constexpr unsigned char kPngSig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        if (std::memcmp(buf, kPngSig, sizeof(kPngSig)) != 0) return false;
        if (std::memcmp(buf + 12, "IHDR", 4) != 0) return false;
        const uint32_t w = (static_cast<uint32_t>(buf[16]) << 24) |
            (static_cast<uint32_t>(buf[17]) << 16) |
            (static_cast<uint32_t>(buf[18]) << 8) |
            static_cast<uint32_t>(buf[19]);
        const uint32_t h = (static_cast<uint32_t>(buf[20]) << 24) |
            (static_cast<uint32_t>(buf[21]) << 16) |
            (static_cast<uint32_t>(buf[22]) << 8) |
            static_cast<uint32_t>(buf[23]);
        if (w == 0 || h == 0 || w > 16384 || h > 16384) return false;
        outW = static_cast<int>(w);
        outH = static_cast<int>(h);
        return true;
    }

    enum class ColAlign { Left, Center, Right };
    ColAlign colAlignFor(size_t idx, size_t nCols) {
        if (nCols >= 4) {
            if (idx == 0) return ColAlign::Left;
            if (idx == 1) return ColAlign::Left;
            if (idx == 2) return ColAlign::Right;
            if (idx == 3) return ColAlign::Right;
        }
        return ColAlign::Center;
    }

    float alignX(float x, float colW, float textW, ColAlign a) {
        switch (a) {
        case ColAlign::Left:   return x + 1.0f;
        case ColAlign::Center: return x + (colW - textW) * 0.5f;
        case ColAlign::Right:  return x + (colW - textW);
        }
        return x;
    }

    float clampf(float v, float lo, float hi) {
        return std::max(lo, std::min(v, hi));
    }

    float quantizeDown(float s) {
        const float q = 64.f;
        return std::max(0.f, std::floor(s * q) / q);
    }

    std::pair<int, int> computeVisibleRange(int totalTables, int pageIndex, int pageSize) {
        if (pageSize <= 0) pageSize = 6;
        if (totalTables <= 0) return { 0, 0 };
        const int pageCount = std::max(1, (totalTables + pageSize - 1) / pageSize);
        const int safePage = (pageIndex % pageCount + pageCount) % pageCount;
        const int start = safePage * pageSize;
        const int count = std::min(pageSize, totalTables - start);
        return { start, count };
    }

    const HighScoreView& emptyGlobalHighScoreView() {
        static const HighScoreView empty;
        return empty;
    }
} // namespace

const HighScoreView& ReloadableGlobalHiscores::currentView_() const {
    return highScoreTablePtr_ ? *highScoreTablePtr_ : emptyGlobalHighScoreView();
}

ReloadableGlobalHiscores::ReloadableGlobalHiscores(
    Configuration& /*config*/,
    std::string textFormat,
    Page& p,
    int displayOffset,
    FontManager* font,
    float baseColumnPadding,
    float baseRowPadding)
    : Component(p)
    , fontInst_(font)
    , textFormat_(std::move(textFormat))
    , baseColumnPadding_(baseColumnPadding)
    , baseRowPadding_(baseRowPadding)
    , displayOffset_(displayOffset)
    , tablesNeedRedraw_(true)
    , needsRedraw_(true)
    , tableTexture_(nullptr)
    , intermediateTexture_(nullptr)
    , prevCompositeTexture_(nullptr)
    , crossfadeTexture_(nullptr)
    , prevGeomW_(-1.f)
    , prevGeomH_(-1.f)
    , prevGeomFont_(-1.f)
    , compW_(0)
    , compH_(0)
    , gridColsHint_(0)
    , cellSpacingH_(0.02f)
    , cellSpacingV_(0.02f)
    , gridPageSize_(6)
    , gridRotatePeriodSec_(8.0f)
    , gridTimerSec_(0.f)
    , gridPageIndex_(0)
    , gridBaselineSlots_(0)
    , gridBaselineCols_(0)
    , gridBaselineRows_(0)
    , gridBaselineCellW_(0.f)
    , gridBaselineCellH_(0.f)
    , gridBaselineValid_(false)
    , reloadDebounceTimer_(0.f)
    , reloadDebounceSec_(0.08f)
    , pagePhase_(PagePhase::Single)
    , pageT_(0.f)
    , pageDurationSec_(1.0f)
    , qrPhase_(QrPhase::Hidden)
    , qrT_(0.f)
    , qrDelaySec_(2.0f)
    , qrFadeSec_(1.0f)
    , qrPlacement_(QrPlacement::TopLeft)
    , qrMarginPx_(8) {
}

ReloadableGlobalHiscores::~ReloadableGlobalHiscores() {
    freeGraphicsMemory();
}

float ReloadableGlobalHiscores::measureTextExact_(FontManager* font, const std::string& text, float scale) const {
    if (!font || text.empty()) return 0.0f;
    const float targetHeight = scale * font->getMaxHeight();
    const auto* mip = font->getMipLevelForHeight(targetHeight);
    if (!mip || mip->height <= 0) return 0.0f;
    auto* engine = font->getTextEngineAtlas(mip);
    if (!engine) return 0.0f;
    float width = 0.0f;
    const float glyphScale = targetHeight / mip->height;
    return engine->measure(text, glyphScale, width, glyphScale < 1.f, baseViewInfo.LetterSpacing) ? width : 0.0f;
}

std::pair<int, int> ReloadableGlobalHiscores::getQrSizeCached_(const std::string& gameId) {
    if (gameId.empty()) return { 0, 0 };
    auto texIt = qrTextureIndex_.find(gameId);
    if (texIt != qrTextureIndex_.end()) {
        return { texIt->second->w, texIt->second->h };
    }
    auto hdrIt = qrHeaderSizeCache_.find(gameId);
    if (hdrIt != qrHeaderSizeCache_.end()) {
        return hdrIt->second;
    }
    const std::string path = Configuration::absolutePath + "/iScored/qr/" + gameId + ".png";
    int w = 0, h = 0;
    if (!readPngDimensions(path, w, h)) {
        w = 0;
        h = 0;
    }
    qrHeaderSizeCache_[gameId] = { w, h };
    return { w, h };
}

SDL_Texture* ReloadableGlobalHiscores::ensureQrTexture_(SDL_Renderer* renderer, const std::string& gameId,
    int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (!renderer || gameId.empty()) return nullptr;

    auto it = qrTextureIndex_.find(gameId);
    if (it != qrTextureIndex_.end()) {
        qrTextureLru_.splice(qrTextureLru_.end(), qrTextureLru_, it->second);
        outW = it->second->w;
        outH = it->second->h;
        return it->second->tex;
    }

    // Evict LRU if full
    if (qrTextureLru_.size() >= kMaxQrTextureCache) {
        auto& oldest = qrTextureLru_.front();
        if (oldest.tex) SDL_DestroyTexture(oldest.tex);
        qrTextureIndex_.erase(oldest.gameId);
        qrTextureLru_.pop_front();
    }

    const std::string path = Configuration::absolutePath + "/iScored/qr/" + gameId + ".png";
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
    if (SDL_Surface* surf = IMG_Load(path.c_str())) {
        tex = SDL_CreateTextureFromSurface(renderer, surf);
        if (tex) {
            SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
            w = surf->w;
            h = surf->h;
        }
        SDL_DestroySurface(surf);
    }

    qrHeaderSizeCache_[gameId] = { w, h };
    qrTextureLru_.push_back({ gameId, tex, w, h });
    qrTextureIndex_[gameId] = std::prev(qrTextureLru_.end());
    outW = w;
    outH = h;
    return tex;
}

void ReloadableGlobalHiscores::clearQrTextureCache_() {
    for (auto& entry : qrTextureLru_) {
        if (entry.tex) SDL_DestroyTexture(entry.tex);
    }
    qrTextureLru_.clear();
    qrTextureIndex_.clear();
}

void ReloadableGlobalHiscores::invalidateSnapshotCache_() {
    snapshotCacheLru_.clear();
    snapshotCacheIndex_.clear();
}

uint64_t ReloadableGlobalHiscores::computeSnapshotAtlasGen_(FontManager* font, const PageSnapshot& snap) const {
    if (!font || font->getMaxHeight() <= 0) return 0;
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        hash ^= v;
        hash *= 1099511628211ULL;
    };
    for (int t = 0; t < snap.visibleCount && t < (int)snap.layouts.size(); ++t) {
        const float targetHeight = snap.layouts[t].finalScale * font->getMaxHeight();
        const auto* mip = font->getMipLevelForHeight(targetHeight);
        if (!mip || mip->height <= 0) continue;
        auto* engine = font->getTextEngineAtlas(mip);
        if (!engine) continue;
        mix(reinterpret_cast<uintptr_t>(engine));
        mix(engine->atlasGeneration());
    }
    return hash;
}

void ReloadableGlobalHiscores::beginContext_(bool resetQr) {
    pagePhase_ = PagePhase::Single;
    pageT_ = 0.f;

    highScoreTablePtr_.reset();
    tableMeasures0_.clear();
    measuresValid_ = false;
    prevSnapshot_.valid = false;

    if (resetQr) {
        qrPhase_ = QrPhase::Hidden;
        qrT_ = 0.f;
    }

    gridPageIndex_ = 0;
    gridTimerSec_ = 0.f;
    gridBaselineValid_ = false;

    needsRedraw_ = true;
    tablesNeedRedraw_ = true;
    reloadDebounceTimer_ = reloadDebounceSec_;

    if (prevCompositeTexture_) {
        SDL_DestroyTexture(prevCompositeTexture_);
        prevCompositeTexture_ = nullptr;
    }
}

void ReloadableGlobalHiscores::beginPageFlip_() {
    if (currentSnapshot_.valid) {
        prevSnapshot_ = currentSnapshot_;
        pagePhase_ = PagePhase::Crossfading;
    } else {
        pagePhase_ = PagePhase::SnapshotPending;
    }
    pageT_ = 0.f;

    needsRedraw_ = true;
    tablesNeedRedraw_ = true;
    reloadDebounceTimer_ = 0.f;
}

void ReloadableGlobalHiscores::computeAlphas_(
    float baseA,
    float& prevCompA,
    float& newCompA) const {
    float t = (pageDurationSec_ > 0.f) ? (pageT_ / pageDurationSec_) : 1.f;
    t = std::clamp(t, 0.f, 1.f);

    if (pagePhase_ == PagePhase::Crossfading) {
        prevCompA = baseA * (1.f - t);
        newCompA = baseA * t;
    }
    else {
        prevCompA = 0.f;
        newCompA = baseA;
    }
}

void ReloadableGlobalHiscores::allocateGraphicsMemory() {
    Component::allocateGraphicsMemory();

    if (tableTexture_) { SDL_DestroyTexture(tableTexture_); tableTexture_ = nullptr; }
    if (intermediateTexture_) { SDL_DestroyTexture(intermediateTexture_); intermediateTexture_ = nullptr; }
    if (prevCompositeTexture_) { SDL_DestroyTexture(prevCompositeTexture_); prevCompositeTexture_ = nullptr; }
    if (crossfadeTexture_) { SDL_DestroyTexture(crossfadeTexture_); crossfadeTexture_ = nullptr; }
    clearQrTextureCache_();
    invalidateSnapshotCache_();
    measuresValid_ = false;
    tableMeasures0_.clear();
    tablesNeedRedraw_ = true;
    needsRedraw_ = true;

    reloadTexture();
}

void ReloadableGlobalHiscores::freeGraphicsMemory() {
    Component::freeGraphicsMemory();
    clearQrTextureCache_();
    invalidateSnapshotCache_();
    qrHeaderSizeCache_.clear();

    if (tableTexture_) { SDL_DestroyTexture(tableTexture_); tableTexture_ = nullptr; }
    if (intermediateTexture_) { SDL_DestroyTexture(intermediateTexture_); intermediateTexture_ = nullptr; }
    if (prevCompositeTexture_) { SDL_DestroyTexture(prevCompositeTexture_); prevCompositeTexture_ = nullptr; }
    if (crossfadeTexture_) { SDL_DestroyTexture(crossfadeTexture_); crossfadeTexture_ = nullptr; }
    currentSnapshot_.valid = false;
    prevSnapshot_.valid = false;
}

void ReloadableGlobalHiscores::deInitializeFonts() {
    invalidateSnapshotCache_();
    if (currentSnapshot_.geom) currentSnapshot_.geom->valid = false;
    if (prevSnapshot_.geom) prevSnapshot_.geom->valid = false;
    measuresValid_ = false;
    tableMeasures0_.clear();
    if (fontInst_) fontInst_->deInitialize();
}

void ReloadableGlobalHiscores::initializeFonts() {
    invalidateSnapshotCache_();
    if (currentSnapshot_.geom) currentSnapshot_.geom->valid = false;
    if (prevSnapshot_.geom) prevSnapshot_.geom->valid = false;
    measuresValid_ = false;
    tableMeasures0_.clear();
    if (fontInst_) fontInst_->initialize();
}

bool ReloadableGlobalHiscores::update(float dt) {
    if (!std::isfinite(dt)) dt = 0.f;
    dt = std::clamp(dt, 0.f, 0.25f);

    const bool componentDone = Component::update(dt);
    const bool visible = (baseViewInfo.Alpha > 0.0f);

    if (pagePhase_ == PagePhase::Crossfading) {
        pageT_ += dt;
        if (pageT_ >= pageDurationSec_) {
            pageT_ = pageDurationSec_;
            pagePhase_ = PagePhase::Single;
            prevSnapshot_.valid = false;
            if (prevCompositeTexture_) {
                SDL_DestroyTexture(prevCompositeTexture_);
                prevCompositeTexture_ = nullptr;
            }
        }
    }

    if (!visible) {
        if (wasVisible_ || currentSnapshot_.valid || prevSnapshot_.valid ||
            !currentView_().tables.empty() || !cachedTableLayouts_.empty() ||
            lastSelectedItem_ != nullptr || !cachedIscoredId_.empty() ||
            !cachedIds_.empty() || !lastSeenHashes_.empty() ||
            prevCompositeTexture_ != nullptr) {
            currentSnapshot_.valid = false;
            currentSnapshot_.layouts.clear();
            currentSnapshot_.gameIds.clear();
            currentSnapshot_.view.reset();
            prevSnapshot_.valid = false;
            prevSnapshot_.layouts.clear();
            prevSnapshot_.gameIds.clear();
            prevSnapshot_.view.reset();
            highScoreTablePtr_.reset();
            cachedTableLayouts_.clear();
            currentGameIds_.clear();
            tableMeasures0_.clear();
            measuresValid_ = false;
            gridBaselineValid_ = false;
            gridPageIndex_ = 0;
            gridTimerSec_ = 0.f;
            pagePhase_ = PagePhase::Single;
            pageT_ = 0.f;
            lastSelectedItem_ = nullptr;
            cachedIscoredId_.clear();
            cachedIds_.clear();
            lastSeenHashes_.clear();
            reloadDebounceTimer_ = 0.f;
            needsRedraw_ = true;
            tablesNeedRedraw_ = true;
            if (prevCompositeTexture_) {
                SDL_DestroyTexture(prevCompositeTexture_);
                prevCompositeTexture_ = nullptr;
            }
        }
        qrPhase_ = QrPhase::Hidden;
        qrT_ = 0.f;
        wasVisible_ = false;
        return componentDone;
    }
    else {
        switch (qrPhase_) {
        case QrPhase::Hidden:
            qrPhase_ = QrPhase::WaitingDelay;
            qrT_ = 0.f;
            break;

        case QrPhase::WaitingDelay:
            qrT_ += dt;
            if (qrT_ >= qrDelaySec_) {
                qrPhase_ = QrPhase::FadingIn;
                qrT_ = 0.f;
                needsRedraw_ = true;
            }
            break;

        case QrPhase::FadingIn:
            qrT_ += dt;
            needsRedraw_ = true;
            if (qrT_ >= qrFadeSec_) {
                qrPhase_ = QrPhase::Visible;
                qrT_ = qrFadeSec_;
                needsRedraw_ = true;
            }
            break;

        case QrPhase::Visible:
            break;
        }
    }

    const bool becameVisible = !wasVisible_;
    wasVisible_ = true;

    if (reloadDebounceTimer_ > 0.f) {
        reloadDebounceTimer_ -= dt;
    }

    const float widthNow = baseViewInfo.Width;
    const float heightNow = baseViewInfo.Height;
    const bool geomChanged =
        (prevGeomW_ != widthNow) ||
        (prevGeomH_ != heightNow) ||
        (prevGeomFont_ != baseViewInfo.FontSize) ||
        (prevGeomLetterSpacing_ != baseViewInfo.LetterSpacing);

    Item const* selectedItem = page.getSelectedItem(displayOffset_);
    const auto qrRevision = GlobalHiScores::getInstance().getQrRevision();
    bool dataChanged = qrRevision != lastSeenQrRevision_;
    if (dataChanged) {
        lastSeenQrRevision_ = qrRevision;
        qrHeaderSizeCache_.clear();
        clearQrTextureCache_();
        invalidateSnapshotCache_();
    }

    const bool selChange =
        (selectedItem != lastSelectedItem_) ||
        (newScrollItemSelected && getMenuScrollReload());

    lastSelectedItem_ = selectedItem;

    bool idsChanged = false;
    const uint64_t globalRev = GlobalHiScores::getInstance().getGlobalRevision();
    const bool checkGlobalHashes = selChange || (globalRev != lastSeenGlobalRevision_);
    lastSeenGlobalRevision_ = globalRev;

    if (selectedItem && !selectedItem->iscoredId.empty()) {
        if (cachedIscoredId_ != selectedItem->iscoredId) {
            cachedIds_.clear();
            Utils::listToVector(selectedItem->iscoredId, cachedIds_, ',');
            cachedIscoredId_ = selectedItem->iscoredId;
            lastSeenHashes_.clear();
            idsChanged = true;
        }

        if (selChange && !idsChanged) {
            lastSeenHashes_.clear();
        }

        if (checkGlobalHashes || idsChanged) {
            for (const auto& id : cachedIds_) {
                const auto hash = GlobalHiScores::getInstance().getContentHash(id);
                const auto it = lastSeenHashes_.find(id);
                if (!hash) {
                    if (it != lastSeenHashes_.end()) {
                        lastSeenHashes_.erase(it);
                        dataChanged = true;
                    }
                }
                else if (it == lastSeenHashes_.end() || it->second != *hash) {
                    dataChanged = true;
                    lastSeenHashes_[id] = *hash;
                }
            }

            if (!lastSeenHashes_.empty()) {
                for (auto it = lastSeenHashes_.begin(); it != lastSeenHashes_.end(); ) {
                    if (std::find(cachedIds_.begin(), cachedIds_.end(), it->first) == cachedIds_.end())
                        it = lastSeenHashes_.erase(it);
                    else
                        ++it;
                }
            }
        }
    }
    else {
        if (!cachedIscoredId_.empty() || !cachedIds_.empty() || !lastSeenHashes_.empty() || currentSnapshot_.valid) {
            cachedIscoredId_.clear();
            cachedIds_.clear();
            lastSeenHashes_.clear();
            dataChanged = true;
        }
    }

    if (selChange || dataChanged) {
        beginContext_(selChange);
        if (becameVisible) {
            reloadDebounceTimer_ = 0.f;
        }
        newItemSelected = false;
        newScrollItemSelected = false;

        if (geomChanged) {
            prevGeomW_ = widthNow;
            prevGeomH_ = heightNow;
            prevGeomFont_ = baseViewInfo.FontSize;
            prevGeomLetterSpacing_ = baseViewInfo.LetterSpacing;
        }

        return componentDone;
    }

    if (geomChanged) {
        prevGeomW_ = widthNow;
        prevGeomH_ = heightNow;
        prevGeomFont_ = baseViewInfo.FontSize;
        prevGeomLetterSpacing_ = baseViewInfo.LetterSpacing;
        needsRedraw_ = true;
        tablesNeedRedraw_ = true;
        measuresValid_ = false;
        tableMeasures0_.clear();
        gridBaselineValid_ = false;
        reloadDebounceTimer_ = becameVisible ? 0.f : reloadDebounceSec_;
    }

    if (!needsRedraw_ && reloadDebounceTimer_ <= 0.f && !currentView_().tables.empty()) {
        const int totalTables = (int)currentView_().tables.size();
        int pageSize = std::max(1, gridBaselineValid_ ? gridBaselineSlots_ : gridPageSize_);

        if (!gridBaselineValid_) {
            FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
            if (font && font->getMaxHeight() > 0 && baseViewInfo.Width > 1.f && baseViewInfo.Height > 1.f) {
                const float baseScale = baseViewInfo.FontSize / (float)font->getMaxHeight();
                computeGridBaseline_(font, totalTables, baseViewInfo.Width, baseViewInfo.Height, baseScale);
                pageSize = std::max(1, gridBaselineValid_ ? gridBaselineSlots_ : gridPageSize_);
            }
        }

        const int pageCount = std::max(1, (totalTables + pageSize - 1) / pageSize);

        if (pageCount > 1) {
            gridTimerSec_ += dt;
            if (gridTimerSec_ >= gridRotatePeriodSec_) {
                gridTimerSec_ = 0.f;
                gridPageIndex_ = (gridPageIndex_ + 1) % pageCount;
                beginPageFlip_();
            }
        }
        else {
            gridTimerSec_ = 0.f;
            gridPageIndex_ = 0;
        }
    }

    return componentDone;
}

void ReloadableGlobalHiscores::ensureBaseMeasurements_(FontManager* font) {
    const HighScoreView& hv = currentView_();
    if (measuresValid_ && tableMeasures0_.size() == hv.tables.size()) return;
    tableMeasures0_.clear();
    if (!font || font->getMaxHeight() <= 0 || hv.tables.empty()) {
        measuresValid_ = true;
        return;
    }

    const float baseScale = baseViewInfo.FontSize / (float)font->getMaxHeight();
    const float drawableH0 = (float)font->getMaxHeight() * baseScale;
    const float lineH0 = drawableH0 * (1.0f + baseRowPadding_);
    const float colPad0 = baseColumnPadding_ * drawableH0;

    tableMeasures0_.reserve(hv.tables.size());
    for (const auto& table : hv.tables) {
        TableMeasure0 tm;
        const size_t nCols = table.columns.size();
        tm.colW0.assign(nCols, 0.f);
        float sumCols = 0.f;
        for (size_t c = 0; c < nCols; ++c) {
            float w = measureTextExact_(font, table.columns[c], baseScale);
            for (size_t r = 0; r < table.rows.size() && r < static_cast<size_t>(kRowsPerPage); ++r) {
                if (c < table.rows[r].size()) {
                    w = std::max(w, measureTextExact_(font, table.rows[r][c], baseScale));
                }
            }
            tm.colW0[c] = w;
            sumCols += w;
        }
        tm.titleW0 = !table.id.empty() ? measureTextExact_(font, table.id, baseScale) : 0.f;
        const float pads = (nCols > 1) ? colPad0 * static_cast<float>(nCols - 1) : 0.f;
        tm.maxTableW0 = std::max(sumCols + pads, tm.titleW0);
        tm.height0 = lineH0 * (1 + (table.id.empty() ? 0 : 1) + kRowsPerPage);
        tableMeasures0_.push_back(std::move(tm));
    }
    measuresValid_ = true;
}

void ReloadableGlobalHiscores::computeGridBaseline_(
    FontManager* font,
    int totalTables,
    float compW,
    float compH,
    float baseScale) {
    gridBaselineValid_ = false;
    gridBaselineSlots_ = 0;
    gridBaselineCols_ = 0;
    gridBaselineRows_ = 0;
    gridBaselineCellW_ = 0.f;
    gridBaselineCellH_ = 0.f;
    gridBaselineRowMin_.clear();

    if (!font || font->getMaxHeight() <= 0 || currentView_().tables.empty() || totalTables <= 0 || compW <= 1.f || compH <= 1.f) {
        return;
    }

    // Measure every table ONCE up front instead of inside (slots x cols) loops
    ensureBaseMeasurements_(font);

    constexpr float kMinTextPx = 28.0f;
    const float baseFontPx = baseScale * (float)font->getMaxHeight();
    float minScaleThreshold = (baseFontPx > 0.f) ? (kMinTextPx / baseFontPx) : 0.f;
    minScaleThreshold = std::clamp(minScaleThreshold, 0.f, 1.f);

    const int configuredPageSize = std::max(1, gridPageSize_);
    const int maxSlots = std::min(configuredPageSize, totalTables);

    const float spacingH = cellSpacingH_ * compW;
    const float spacingV = cellSpacingV_ * compH;
    auto ceilDiv = [](int a, int b) { return (a + b - 1) / b; };

    const int measureCount = std::min(maxSlots, (int)tableMeasures0_.size());
    std::vector<float> tableAspect(measureCount, 1.0f);
    for (int t = 0; t < measureCount; ++t) {
        const auto& tm = tableMeasures0_[t];
        if (tm.height0 > 0.f && tm.maxTableW0 > 0.f) {
            tableAspect[t] = tm.maxTableW0 / tm.height0;
        }
    }

    struct Candidate {
        bool valid = false;
        int slots = 0;
        int cols = 0;
        int rows = 0;
        float cellW = 0.f;
        float cellH = 0.f;
        float minRowScale = 0.f;
        float shapeFit = -1e9f;
        std::vector<float> rowMin;
    };

    Candidate best;

    for (int slots = maxSlots; slots >= 1; --slots) {
        int colStart = 1;
        int colEnd = slots;
        if (gridColsHint_ > 0) {
            const int hinted = std::max(1, std::min(gridColsHint_, slots));
            colStart = hinted;
            colEnd = hinted;
        }

        Candidate bestForThisSlots;
        const int firstPageCount = std::min(slots, totalTables);
        std::vector<float> needScale(firstPageCount, 1.0f);

        for (int cols = colStart; cols <= colEnd; ++cols) {
            const int rows = ceilDiv(slots, cols);
            const float totalW = compW - spacingH * (cols - 1);
            const float totalH = compH - spacingV * (rows - 1);
            if (totalW <= 1.f || totalH <= 1.f) continue;

            const float cellW = totalW / (float)cols;
            const float cellH = totalH / (float)rows;
            if (cellW <= 1.f || cellH <= 1.f) continue;

            for (int t = 0; t < firstPageCount; ++t) {
                const auto& tm = tableMeasures0_[t];
                const float sW = (tm.maxTableW0 > 0.f) ? (cellW / tm.maxTableW0) : 1.0f;
                const float sH = (tm.height0 > 0.f) ? (cellH / tm.height0) : 1.0f;
                needScale[t] = std::min({ 1.0f, std::max(0.f, sW), std::max(0.f, sH) });
            }

            std::vector<float> rowMin(rows, 1.0f);
            for (int r = 0; r < rows; ++r) {
                float s = 1.0f;
                for (int c = 0; c < cols; ++c) {
                    const int i = r * cols + c;
                    if (i >= firstPageCount) break;
                    s = std::min(s, needScale[i]);
                }
                rowMin[r] = quantizeDown(s);
            }

            const float minRowScale = *std::min_element(rowMin.begin(), rowMin.end());
            if (minRowScale < minScaleThreshold) continue;

            float avgAspect = 1.0f;
            if (firstPageCount > 0) {
                float sum = 0.f;
                for (int t = 0; t < firstPageCount; ++t) sum += tableAspect[t];
                avgAspect = sum / (float)firstPageCount;
                if (!std::isfinite(avgAspect) || avgAspect <= 0.f) avgAspect = 1.0f;
            }

            const float cellAspect = (cellH > 0.f) ? (cellW / cellH) : 1.0f;
            const float eps = 1e-3f;
            const float shapeFit = -std::abs(std::log((cellAspect + eps) / (avgAspect + eps)));

            if (!bestForThisSlots.valid ||
                (shapeFit > bestForThisSlots.shapeFit + 1e-6f) ||
                (std::abs(shapeFit - bestForThisSlots.shapeFit) <= 1e-6f && minRowScale > bestForThisSlots.minRowScale + 1e-6f)) {

                bestForThisSlots.valid = true;
                bestForThisSlots.slots = slots;
                bestForThisSlots.cols = cols;
                bestForThisSlots.rows = rows;
                bestForThisSlots.cellW = cellW;
                bestForThisSlots.cellH = cellH;
                bestForThisSlots.minRowScale = minRowScale;
                bestForThisSlots.shapeFit = shapeFit;
                bestForThisSlots.rowMin = std::move(rowMin);
            }
        }

        if (bestForThisSlots.valid) {
            best = std::move(bestForThisSlots);
            break;
        }
    }

    if (!best.valid) {
        gridBaselineSlots_ = std::min(1, totalTables);
        gridBaselineCols_ = 1;
        gridBaselineRows_ = 1;
        gridBaselineCellW_ = compW;
        gridBaselineCellH_ = compH;
        gridBaselineRowMin_.assign(1, 1.f);
        gridBaselineValid_ = true;
        return;
    }

    gridBaselineSlots_ = best.slots;
    gridBaselineCols_ = best.cols;
    gridBaselineRows_ = best.rows;
    gridBaselineCellW_ = best.cellW;
    gridBaselineCellH_ = best.cellH;
    gridBaselineRowMin_ = std::move(best.rowMin);
    gridBaselineValid_ = true;
}

void ReloadableGlobalHiscores::reloadTexture() {
    auto placeQrInPanel = [&](const SDL_FRect& panel, int qrW, int qrH) -> SDL_FRect {
        SDL_FRect r{};
        float x = 0.f, y = 0.f;
        switch (qrPlacement_) {
        case QrPlacement::TopCentered:
            x = panel.x + (panel.w - qrW) * 0.5f;
            y = panel.y - qrMarginPx_ - qrH;
            break;
        case QrPlacement::BottomCenter:
            x = panel.x + (panel.w - qrW) * 0.5f;
            y = panel.y + panel.h + qrMarginPx_;
            break;
        case QrPlacement::TopRight:
            x = panel.x + panel.w + qrMarginPx_;
            y = panel.y + qrMarginPx_;
            break;
        case QrPlacement::TopLeft:
            x = panel.x - qrMarginPx_ - qrW;
            y = panel.y + qrMarginPx_;
            break;
        case QrPlacement::BottomRight:
            x = panel.x + panel.w + qrMarginPx_;
            y = panel.y + panel.h - qrH - qrMarginPx_;
            break;
        case QrPlacement::BottomLeft:
            x = panel.x - qrMarginPx_ - qrW;
            y = panel.y + panel.h - qrH - qrMarginPx_;
            break;
        case QrPlacement::RightMiddle:
            x = panel.x + panel.w + qrMarginPx_;
            y = panel.y + (panel.h - qrH) * 0.5f;
            break;
        case QrPlacement::LeftMiddle:
            x = panel.x - qrMarginPx_ - qrW;
            y = panel.y + (panel.h - qrH) * 0.5f;
            break;
        }
        r.x = std::round(x);
        r.y = std::round(y);
        r.w = std::round((float)qrW);
        r.h = std::round((float)qrH);
        return r;
    };

    Item* selectedItem = page.getSelectedItem(displayOffset_);
    FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
    if (!selectedItem || !font || font->getMaxHeight() <= 0) {
        highScoreTablePtr_.reset();
        currentSnapshot_.valid = false;
        prevSnapshot_.valid = false;
        cachedTableLayouts_.clear();
        currentGameIds_.clear();
        qrPhase_ = QrPhase::Hidden;
        qrT_ = 0.f;
        tablesNeedRedraw_ = false;
        needsRedraw_ = false;
        return;
    }

    const uint64_t globalRev = GlobalHiScores::getInstance().getGlobalRevision();
    char snapKeyBuf[160];
    std::snprintf(snapKeyBuf, sizeof(snapKeyBuf), "|%llu|%d|%d|%d|%.2f|%.3f|%p|%llu",
        static_cast<unsigned long long>(globalRev),
        gridPageIndex_,
        static_cast<int>(std::lround(baseViewInfo.Width * 10.f)),
        static_cast<int>(std::lround(baseViewInfo.Height * 10.f)),
        baseViewInfo.FontSize,
        baseViewInfo.LetterSpacing,
        static_cast<const void*>(font),
        static_cast<unsigned long long>(font->getResourceGeneration()));
    const std::string snapCacheKey = selectedItem->iscoredId + "|" + selectedItem->iscoredType + snapKeyBuf;

    if (tablesNeedRedraw_) {
        auto cacheIt = snapshotCacheIndex_.find(snapCacheKey);
        if (cacheIt != snapshotCacheIndex_.end()) {
            snapshotCacheLru_.splice(snapshotCacheLru_.end(), snapshotCacheLru_, cacheIt->second);
            const SnapshotCacheEntry& entry = *cacheIt->second;
            currentSnapshot_ = entry.snapshot;
            highScoreTablePtr_ = currentSnapshot_.view;
            cachedTableLayouts_ = currentSnapshot_.layouts;
            currentGameIds_ = currentSnapshot_.gameIds;
            gridBaselineValid_ = entry.gridBaselineValid;
            gridBaselineSlots_ = entry.gridBaselineSlots;
            gridBaselineCols_ = entry.gridBaselineCols;
            gridBaselineRows_ = entry.gridBaselineRows;
            gridBaselineCellW_ = entry.gridBaselineCellW;
            gridBaselineCellH_ = entry.gridBaselineCellH;
            gridBaselineRowMin_ = entry.gridBaselineRowMin;
            compW_ = (int)std::lround(baseViewInfo.ScaledWidth());
            compH_ = (int)std::lround(baseViewInfo.ScaledHeight());
            tablesNeedRedraw_ = false;
            needsRedraw_ = false;
            return;
        }
    }

    if (currentView_().tables.empty() || tablesNeedRedraw_) {
        highScoreTablePtr_ = std::make_shared<const HighScoreView>(
            GlobalHiScores::getInstance().getTable({ selectedItem->iscoredId, selectedItem->iscoredType }));
        measuresValid_ = false;
        tableMeasures0_.clear();
    }

    const HighScoreView& hv = currentView_();
    if (hv.tables.empty()) {
        currentSnapshot_.valid = false;
        prevSnapshot_.valid = false;
        cachedTableLayouts_.clear();
        currentGameIds_.clear();
        qrPhase_ = QrPhase::Hidden;
        qrT_ = 0.f;
        tablesNeedRedraw_ = false;
        needsRedraw_ = false;
        return;
    }

    const int totalTables = (int)hv.tables.size();
    const float compW = baseViewInfo.Width;
    const float compH = baseViewInfo.Height;
    const float baseScale = baseViewInfo.FontSize / (float)font->getMaxHeight();
    const float drawableH0 = (float)font->getMaxHeight() * baseScale;
    const float lineH0 = drawableH0 * (1.0f + baseRowPadding_);
    const float colPad0 = baseColumnPadding_ * drawableH0;
    constexpr float kPanelGuardPx = 1.0f;

    compW_ = (int)std::lround(baseViewInfo.ScaledWidth());
    compH_ = (int)std::lround(baseViewInfo.ScaledHeight());

    if (!gridBaselineValid_) {
        computeGridBaseline_(font, totalTables, compW, compH, baseScale);
    }
    const int cols = gridBaselineCols_;
    const int rows = gridBaselineRows_;
    const float cellW = gridBaselineCellW_;
    const float cellH = gridBaselineCellH_;
    const float spacingH = cellSpacingH_ * compW;
    const float spacingV = cellSpacingV_ * compH;
    const int pageSize = std::max(1, gridBaselineValid_ ? gridBaselineSlots_ : gridPageSize_);

    const auto [startIdx, Nvisible] = computeVisibleRange(totalTables, gridPageIndex_, pageSize);
    if (Nvisible <= 0) {
        needsRedraw_ = true;
        return;
    }

    std::vector<std::string> gameIds;
    if (!selectedItem->iscoredId.empty()) {
        Utils::listToVector(selectedItem->iscoredId, gameIds, ',');
    }
    currentGameIds_ = gameIds;

    // QR sizes via 24-byte header cache ONLY — zero PNG decompression during scroll!
    std::vector<std::pair<int, int>> qrSizes(Nvisible, { 0, 0 });
    for (int t = 0; t < Nvisible; ++t) {
        const int gi = startIdx + t;
        if (gi < (int)gameIds.size()) {
            qrSizes[t] = getQrSizeCached_(gameIds[gi]);
        }
    }

    if (tablesNeedRedraw_) {
        ensureBaseMeasurements_(font);

        struct Margins { float L = 0, R = 0, T = 0, B = 0; };
        std::vector<Margins> qrReserve(Nvisible);
        for (int t = 0; t < Nvisible; ++t) {
            const auto& [qrW, qrH] = qrSizes[t];
            if (qrW == 0 || qrH == 0) continue;
            auto& m = qrReserve[t];
            switch (qrPlacement_) {
            case QrPlacement::TopCentered:  m.T = (float)qrMarginPx_ + (float)qrH; break;
            case QrPlacement::BottomCenter: m.B = (float)qrMarginPx_ + (float)qrH; break;
            case QrPlacement::LeftMiddle:
            case QrPlacement::TopLeft:
            case QrPlacement::BottomLeft:   m.L = (float)qrMarginPx_ + (float)qrW; break;
            case QrPlacement::RightMiddle:
            case QrPlacement::TopRight:
            case QrPlacement::BottomRight:  m.R = (float)qrMarginPx_ + (float)qrW; break;
            }
        }

        size_t maxCols = 0;
        for (int gi = 0; gi < totalTables; ++gi) {
            maxCols = std::max(maxCols, hv.tables[gi].columns.size());
        }
        if (maxCols == 0) { needsRedraw_ = true; return; }

        std::vector<float> maxColW0(maxCols, 0.f);
        float maxTitleW0 = 0.f;
        float height0Max = 0.f;
        for (int gi = 0; gi < totalTables; ++gi) {
            const auto& tm = tableMeasures0_[gi];
            for (size_t c = 0; c < tm.colW0.size(); ++c) {
                maxColW0[c] = std::max(maxColW0[c], tm.colW0[c]);
            }
            maxTitleW0 = std::max(maxTitleW0, tm.titleW0);
            height0Max = std::max(height0Max, tm.height0);
        }

        float sumCols0 = 0.f;
        for (float w : maxColW0) sumCols0 += w;
        float sharedPad0 = colPad0;
        float sharedW0_exact = sumCols0 + (float)(std::max<size_t>(1, maxCols) - 1) * sharedPad0;
        if (sharedW0_exact < maxTitleW0) {
            const int gaps = (int)std::max<size_t>(1, maxCols - 1);
            const float grow0 = maxTitleW0 - sharedW0_exact;
            sharedPad0 += grow0 / (float)gaps;
            sharedW0_exact = maxTitleW0;
        }
        sharedW0_exact += 2.0f * kPanelGuardPx;

        std::vector<float> needScale(Nvisible, 1.f);
        constexpr float fitEps = 0.5f;
        for (int t = 0; t < Nvisible; ++t) {
            const float availW = std::max(0.0f, cellW - (qrReserve[t].L + qrReserve[t].R) - fitEps);
            const float availH = std::max(0.0f, cellH - (qrReserve[t].T + qrReserve[t].B) - fitEps);
            const float sW = sharedW0_exact > 0 ? (availW / sharedW0_exact) : 1.0f;
            const float h0 = std::max(height0Max, tableMeasures0_[startIdx + t].height0);
            const float sH = h0 > 0 ? (availH / h0) : 1.0f;
            needScale[t] = std::min(std::min(1.0f, std::max(0.0f, sW)),
                std::min(1.0f, std::max(0.0f, sH)));
        }

        std::vector<float> rowScale(rows, 1.f);
        for (int r = 0; r < rows; ++r) {
            float s = 1.f;
            for (int c = 0; c < cols; ++c) {
                const int i = r * cols + c;
                if (i >= Nvisible) break;
                s = std::min(s, needScale[i]);
            }
            rowScale[r] = quantizeDown(s);
        }

        cachedTableLayouts_.assign(Nvisible, TableLayout{});
        for (int t = 0; t < Nvisible; ++t) {
            const int gi = startIdx + t;
            const auto& table = hv.tables[gi];
            const int slotCol = (t % cols);
            const int slotRow = (t / cols);

            const float xCell = std::round(slotCol * (cellW + spacingH));
            const float yCell = std::round(slotRow * (cellH + spacingV));

            const float finalScale = baseScale * rowScale[std::min(slotRow, rows - 1)];
            const float ratio = (baseScale > 0.f) ? (finalScale / baseScale) : 1.0f;

            const float drawableH = (float)font->getMaxHeight() * finalScale;
            const float lineH = drawableH * (1.0f + baseRowPadding_);
            const float colPad = sharedPad0 * ratio;

            TableLayout& L = cachedTableLayouts_[t];
            L.tableIndex = gi;
            L.finalScale = finalScale;
            L.ratio = ratio;
            L.lineH = lineH;
            L.colPad = colPad;
            L.maxCols = maxCols;
            L.colW.assign(maxCols, 0.f);

            float totalWCols = 0.f;
            for (size_t c = 0; c < maxCols; ++c) {
                L.colW[c] = maxColW0[c] * ratio;
                totalWCols += L.colW[c];
                if (c + 1 < maxCols) totalWCols += colPad;
            }
            totalWCols += 2.0f * kPanelGuardPx;

            L.titleH = table.id.empty() ? 0.f : lineH;
            L.headerH = lineH;
            L.dataH = lineH * kRowsPerPage;
            L.panelH = L.titleH + L.headerH + L.dataH;
            L.panelW = totalWCols;

            const int extraL = (int)std::lround(qrReserve[t].L);
            const int extraR = (int)std::lround(qrReserve[t].R);
            const int extraT = (int)std::lround(qrReserve[t].T);
            const int extraB = (int)std::lround(qrReserve[t].B);

            const float anchorW = L.panelW + (float)(extraL + extraR);
            const float anchorH = L.panelH + (float)(extraT + extraB);
            float anchorX = xCell + (cellW - anchorW) * 0.5f;
            float anchorY = yCell + (cellH - anchorH) * 0.5f;
            anchorX = std::round(clampf(anchorX, xCell, xCell + cellW - anchorW));
            anchorY = std::round(clampf(anchorY, yCell, yCell + cellH - anchorH));

            L.anchorX = anchorX;
            L.anchorY = anchorY;
            L.drawX0 = anchorX + (float)extraL + kPanelGuardPx;
            L.panelRect = {
                L.drawX0 - kPanelGuardPx,
                anchorY + (float)extraT,
                L.panelW,
                L.panelH
            };

            // Pre-measure cell/header/title widths at finalScale ONCE
            L.titleWidth = !table.id.empty() ? measureTextExact_(font, table.id, finalScale) : 0.f;
            L.headerWidths.assign(maxCols, 0.f);
            for (size_t c = 0; c < maxCols; ++c) {
                if (c < table.columns.size() && !table.columns[c].empty()) {
                    L.headerWidths[c] = measureTextExact_(font, table.columns[c], finalScale);
                }
            }
            L.cellWidths.assign(kRowsPerPage * maxCols, 0.f);
            for (int r = 0; r < kRowsPerPage && r < (int)table.rows.size(); ++r) {
                const auto& row = table.rows[r];
                for (size_t c = 0; c < maxCols && c < row.size(); ++c) {
                    if (!row[c].empty()) {
                        L.cellWidths[static_cast<size_t>(r) * maxCols + c] =
                            measureTextExact_(font, row[c], finalScale);
                    }
                }
            }

            L.qrSrcW = qrSizes[t].first;
            L.qrSrcH = qrSizes[t].second;
            L.qrHave = (L.qrSrcW > 0 && L.qrSrcH > 0);
            if (L.qrHave) {
                L.qrDst = placeQrInPanel(L.panelRect, L.qrSrcW, L.qrSrcH);
            }
            L.qrDstDirty = false;
        }

        currentSnapshot_.view = highScoreTablePtr_;
        currentSnapshot_.layouts = cachedTableLayouts_;
        currentSnapshot_.gameIds = gameIds;
        currentSnapshot_.startIdx = startIdx;
        currentSnapshot_.visibleCount = Nvisible;
        currentSnapshot_.valid = true;
        currentSnapshot_.geom = std::make_shared<SnapshotGeomCache>();
        tablesNeedRedraw_ = false;

        if (!snapCacheKey.empty()) {
            if (snapshotCacheLru_.size() >= kMaxSnapshotCache) {
                snapshotCacheIndex_.erase(snapshotCacheLru_.front().key);
                snapshotCacheLru_.pop_front();
            }
            SnapshotCacheEntry entry;
            entry.key = snapCacheKey;
            entry.snapshot = currentSnapshot_;
            entry.gridBaselineValid = gridBaselineValid_;
            entry.gridBaselineSlots = gridBaselineSlots_;
            entry.gridBaselineCols = gridBaselineCols_;
            entry.gridBaselineRows = gridBaselineRows_;
            entry.gridBaselineCellW = gridBaselineCellW_;
            entry.gridBaselineCellH = gridBaselineCellH_;
            entry.gridBaselineRowMin = gridBaselineRowMin_;
            auto it = snapshotCacheIndex_.find(snapCacheKey);
            if (it != snapshotCacheIndex_.end()) {
                *it->second = std::move(entry);
                snapshotCacheLru_.splice(snapshotCacheLru_.end(), snapshotCacheLru_, it->second);
            } else {
                snapshotCacheLru_.push_back(std::move(entry));
                snapshotCacheIndex_[snapCacheKey] = std::prev(snapshotCacheLru_.end());
            }
        }
    }

    needsRedraw_ = false;
}

bool ReloadableGlobalHiscores::drawSnapshotBatched_(SDL_Renderer* renderer, FontManager* font,
    const PageSnapshot& snap, float originX, float originY,
    float pageAlpha, float qrAlphaF, bool drawQrs,
    int layoutW, int layoutH) {
    if (!snap.valid || pageAlpha <= 0.0f || !renderer || !font || font->getMaxHeight() <= 0) return true;

    if (!snap.geom) snap.geom = std::make_shared<SnapshotGeomCache>();
    SnapshotGeomCache& geom = *snap.geom;

    const int monitor = baseViewInfo.Monitor;
    const int rot = SDL::getRotation(monitor);
    const bool mirror = SDL::isMirrorEnabled(monitor);
    const uint32_t textColorRgba =
        (static_cast<uint32_t>(baseViewInfo.textColor.r) << 24) |
        (static_cast<uint32_t>(baseViewInfo.textColor.g) << 16) |
        (static_cast<uint32_t>(baseViewInfo.textColor.b) << 8) |
        static_cast<uint32_t>(baseViewInfo.textColor.a);
    const uint64_t fontGen = font->getResourceGeneration();
    const uint64_t atlasGen = computeSnapshotAtlasGen_(font, snap);

    const bool cacheHit = geom.valid &&
        geom.originX == originX &&
        geom.originY == originY &&
        geom.layoutW == layoutW &&
        geom.layoutH == layoutH &&
        geom.monitor == monitor &&
        geom.rot == rot &&
        geom.mirror == mirror &&
        geom.containerX == baseViewInfo.ContainerX &&
        geom.containerY == baseViewInfo.ContainerY &&
        geom.containerW == baseViewInfo.ContainerWidth &&
        geom.containerH == baseViewInfo.ContainerHeight &&
        geom.textColorRgba == textColorRgba &&
        geom.letterSpacing == baseViewInfo.LetterSpacing &&
        geom.font == font &&
        geom.fontGen == fontGen &&
        geom.atlasGen == atlasGen;

    if (!cacheHit) {
        ViewInfo textView = baseViewInfo;
        textView.Alpha = 1.0f;
        textView.ImageWidth = 0.0f;
        textView.ImageHeight = 0.0f;

        uint64_t builtAtlasGen = atlasGen;
        for (int attempt = 0; attempt < 2; ++attempt) {
            geom.outline.clear();
            geom.fill.clear();
            GeometryBatch outlineBatch(&geom.outline);
            GeometryBatch fillBatch(&geom.fill);

            const HighScoreView& snapHv = snap.view ? *snap.view : emptyGlobalHighScoreView();
            for (int t = 0; t < snap.visibleCount && t < (int)snap.layouts.size(); ++t) {
                const auto& L = snap.layouts[t];
                if (L.tableIndex < 0 || L.tableIndex >= (int)snapHv.tables.size()) continue;
                const auto& table = snapHv.tables[L.tableIndex];

                const float targetHeight = L.finalScale * font->getMaxHeight();
                const auto* mip = font->getMipLevelForHeight(targetHeight);
                if (!mip || mip->height <= 0) continue;
                auto* engine = font->getTextEngineAtlas(mip);
                if (!engine) continue;
                const float glyphScale = targetHeight / mip->height;

                const float drawX0 = originX + L.drawX0;
                float y = originY + L.panelRect.y;

                if (!table.id.empty()) {
                    const float x = std::round((L.panelW - L.titleWidth) * 0.5f);
                    if (!engine->appendTransformed(outlineBatch, fillBatch, table.id,
                        drawX0 + x, std::round(y), glyphScale,
                        baseViewInfo.textColor, textView, layoutW, layoutH,
                        nullptr, glyphScale < 1.f)) return false;
                    y += L.lineH;
                }

                {
                    float x = 0.f;
                    for (size_t c = 0; c < L.maxCols; ++c) {
                        if (c < table.columns.size() && !table.columns[c].empty()) {
                            const float xAligned = std::round(drawX0 + x + (L.colW[c] - L.headerWidths[c]) * 0.5f);
                            if (!engine->appendTransformed(outlineBatch, fillBatch, table.columns[c],
                                xAligned, std::round(y), glyphScale,
                                baseViewInfo.textColor, textView, layoutW, layoutH,
                                nullptr, glyphScale < 1.f)) return false;
                        }
                        x += L.colW[c];
                        if (c + 1 < L.maxCols) x += L.colPad;
                    }
                    y += L.lineH;
                }

                for (int r = 0; r < kRowsPerPage && r < (int)table.rows.size(); ++r) {
                    const auto& rowV = table.rows[r];
                    float x = 0.f;
                    for (size_t c = 0; c < L.maxCols; ++c) {
                        if (c < rowV.size() && !rowV[c].empty()) {
                            const float tw = L.cellWidths[static_cast<size_t>(r) * L.maxCols + c];
                            const bool ph = (r < (int)table.isPlaceholder.size() &&
                                c < table.isPlaceholder[r].size())
                                ? table.isPlaceholder[r][c] : false;
                            const ColAlign a = ph ? ColAlign::Center : colAlignFor(c, L.maxCols);
                            const float xAligned = alignX(drawX0 + x, L.colW[c], tw, a);
                            if (!engine->appendTransformed(outlineBatch, fillBatch, rowV[c],
                                std::round(xAligned), std::round(y), glyphScale,
                                baseViewInfo.textColor, textView, layoutW, layoutH,
                                nullptr, glyphScale < 1.f)) return false;
                        }
                        x += L.colW[c];
                        if (c + 1 < L.maxCols) x += L.colPad;
                    }
                    y += L.lineH;
                }
            }

            if (!outlineBatch.flush()) return false;
            if (!fillBatch.flush()) return false;

            const uint64_t afterAtlasGen = computeSnapshotAtlasGen_(font, snap);
            if (afterAtlasGen == builtAtlasGen || attempt == 1) {
                builtAtlasGen = afterAtlasGen;
                break;
            }
            builtAtlasGen = afterAtlasGen;
        }

        geom.originX = originX;
        geom.originY = originY;
        geom.layoutW = layoutW;
        geom.layoutH = layoutH;
        geom.monitor = monitor;
        geom.rot = rot;
        geom.mirror = mirror;
        geom.containerX = baseViewInfo.ContainerX;
        geom.containerY = baseViewInfo.ContainerY;
        geom.containerW = baseViewInfo.ContainerWidth;
        geom.containerH = baseViewInfo.ContainerHeight;
        geom.textColorRgba = textColorRgba;
        geom.letterSpacing = baseViewInfo.LetterSpacing;
        geom.font = font;
        geom.fontGen = fontGen;
        geom.atlasGen = builtAtlasGen;
        geom.valid = true;
    }

    if (!geom.outline.draw(pageAlpha)) return false;
    if (!geom.fill.draw(pageAlpha)) return false;

    if (drawQrs && qrAlphaF > 0.f) {
        const float qrEffectiveAlpha = pageAlpha * qrAlphaF;
        if (qrEffectiveAlpha > 0.f) {
            for (int t = 0; t < snap.visibleCount && t < (int)snap.layouts.size(); ++t) {
                const auto& L = snap.layouts[t];
                const int gi = snap.startIdx + t;
                if (!L.qrHave || gi >= (int)snap.gameIds.size()) continue;
                int qw = 0, qh = 0;
                SDL_Texture* tex = ensureQrTexture_(renderer, snap.gameIds[gi], qw, qh);
                if (!tex || qw <= 0 || qh <= 0) continue;

                SDL_FRect dst{
                    originX + L.qrDst.x,
                    originY + L.qrDst.y,
                    L.qrDst.w,
                    L.qrDst.h
                };
                ViewInfo qrView = baseViewInfo;
                qrView.ImageWidth = static_cast<float>(qw);
                qrView.ImageHeight = static_cast<float>(qh);
                SDL::renderCopyF(tex, qrEffectiveAlpha, nullptr, &dst, qrView, layoutW, layoutH);
            }
        }
    }
    return true;
}

bool ReloadableGlobalHiscores::ensureFallbackTextures_(SDL_Renderer* renderer, int compositeW, int compositeH) {
    if (!renderer || compositeW <= 0 || compositeH <= 0) return false;
    if (!intermediateTexture_ || compW_ != compositeW || compH_ != compositeH) {
        if (intermediateTexture_) SDL_DestroyTexture(intermediateTexture_);
        intermediateTexture_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
            SDL_TEXTUREACCESS_TARGET, compositeW, compositeH);
        if (!intermediateTexture_) return false;
        SDL_SetTextureBlendMode(intermediateTexture_, SDL_BLENDMODE_BLEND);
    }
    return true;
}

void ReloadableGlobalHiscores::renderSnapshotToFallback_(SDL_Renderer* renderer, FontManager* font,
    const PageSnapshot& snap, float qrAlphaF, bool drawQrs) {
    if (!intermediateTexture_ || !snap.valid || !renderer || !font) return;
    SDL_Texture* old = SDL_GetRenderTarget(renderer);
    SDL_SetRenderTarget(renderer, intermediateTexture_);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

    const HighScoreView& snapHv = snap.view ? *snap.view : emptyGlobalHighScoreView();
    GeometryBatch outlineBatch, fillBatch;
    for (int t = 0; t < snap.visibleCount && t < (int)snap.layouts.size(); ++t) {
        const auto& L = snap.layouts[t];
        if (L.tableIndex < 0 || L.tableIndex >= (int)snapHv.tables.size()) continue;
        const auto& table = snapHv.tables[L.tableIndex];
        const float targetHeight = L.finalScale * font->getMaxHeight();
        const auto* mip = font->getMipLevelForHeight(targetHeight);
        if (!mip || mip->height <= 0) continue;
        auto* engine = font->getTextEngineAtlas(mip);
        if (!engine) continue;
        const float glyphScale = targetHeight / mip->height;

        float y = L.panelRect.y;
        if (!table.id.empty()) {
            const float x = std::round((L.panelW - L.titleWidth) * 0.5f);
            engine->append(outlineBatch, fillBatch, table.id, L.drawX0 + x, std::round(y),
                glyphScale, baseViewInfo.textColor, glyphScale < 1.f, baseViewInfo.LetterSpacing);
            y += L.lineH;
        }
        float hx = 0.f;
        for (size_t c = 0; c < L.maxCols; ++c) {
            if (c < table.columns.size() && !table.columns[c].empty()) {
                const float xAligned = std::round(L.drawX0 + hx + (L.colW[c] - L.headerWidths[c]) * 0.5f);
                engine->append(outlineBatch, fillBatch, table.columns[c], xAligned, std::round(y),
                    glyphScale, baseViewInfo.textColor, glyphScale < 1.f, baseViewInfo.LetterSpacing);
            }
            hx += L.colW[c] + (c + 1 < L.maxCols ? L.colPad : 0.f);
        }
        y += L.lineH;
        for (int r = 0; r < kRowsPerPage && r < (int)table.rows.size(); ++r) {
            const auto& rowV = table.rows[r];
            float rx = 0.f;
            for (size_t c = 0; c < L.maxCols; ++c) {
                if (c < rowV.size() && !rowV[c].empty()) {
                    const float tw = L.cellWidths[static_cast<size_t>(r) * L.maxCols + c];
                    const bool ph = (r < (int)table.isPlaceholder.size() &&
                        c < table.isPlaceholder[r].size()) ? table.isPlaceholder[r][c] : false;
                    const float xAligned = alignX(L.drawX0 + rx, L.colW[c], tw,
                        ph ? ColAlign::Center : colAlignFor(c, L.maxCols));
                    engine->append(outlineBatch, fillBatch, rowV[c], std::round(xAligned), std::round(y),
                        glyphScale, baseViewInfo.textColor, glyphScale < 1.f, baseViewInfo.LetterSpacing);
                }
                rx += L.colW[c] + (c + 1 < L.maxCols ? L.colPad : 0.f);
            }
            y += L.lineH;
        }
    }
    outlineBatch.flush();
    fillBatch.flush();

    if (drawQrs && qrAlphaF > 0.f) {
        const Uint8 a = static_cast<Uint8>(std::lround(std::clamp(qrAlphaF, 0.f, 1.f) * 255.f));
        for (int t = 0; t < snap.visibleCount && t < (int)snap.layouts.size(); ++t) {
            const auto& L = snap.layouts[t];
            const int gi = snap.startIdx + t;
            if (!L.qrHave || gi >= (int)snap.gameIds.size()) continue;
            int qw = 0, qh = 0;
            SDL_Texture* tex = ensureQrTexture_(renderer, snap.gameIds[gi], qw, qh);
            if (!tex) continue;
            SDL_SetTextureAlphaMod(tex, a);
            SDL_RenderTexture(renderer, tex, nullptr, &L.qrDst);
        }
    }
    SDL_SetRenderTarget(renderer, old);
}

void ReloadableGlobalHiscores::draw() {
    Component::draw();
    if (baseViewInfo.Alpha <= 0.0f) return;

    if (needsRedraw_ && reloadDebounceTimer_ <= 0.f) {
        reloadTexture();
    }

    SDL_Renderer* renderer = SDL::getRenderer(baseViewInfo.Monitor);
    FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
    if (!renderer || !font || !currentSnapshot_.valid) return;

    const float baseAlpha = baseViewInfo.Alpha;
    const int layoutW = page.getLayoutWidthByMonitor(baseViewInfo.Monitor);
    const int layoutH = page.getLayoutHeightByMonitor(baseViewInfo.Monitor);

    float prevCompA = 0.f, newCompA = baseAlpha;
    computeAlphas_(baseAlpha, prevCompA, newCompA);

    const bool drawQrs = (qrPhase_ == QrPhase::FadingIn || qrPhase_ == QrPhase::Visible);
    float qrAlphaF = 0.f;
    if (drawQrs) {
        qrAlphaF = (qrPhase_ == QrPhase::FadingIn && qrFadeSec_ > 0.f)
            ? std::clamp(qrT_ / qrFadeSec_, 0.f, 1.f)
            : 1.f;
    }

    const bool canDrawDirect =
        (std::abs(baseViewInfo.Angle) <= 0.001f) && !baseViewInfo.hasReflection;

    if (canDrawDirect) {
        const float originX = baseViewInfo.XRelativeToOrigin();
        const float originY = baseViewInfo.YRelativeToOrigin();

        if (pagePhase_ == PagePhase::Crossfading && prevSnapshot_.valid && prevCompA > 0.f) {
            drawSnapshotBatched_(renderer, font, prevSnapshot_, originX, originY,
                prevCompA, qrAlphaF, drawQrs, layoutW, layoutH);
        }
        if (newCompA > 0.f) {
            drawSnapshotBatched_(renderer, font, currentSnapshot_, originX, originY,
                newCompA, qrAlphaF, drawQrs, layoutW, layoutH);
        }
        return;
    }

    // Fallback offscreen target path when component uses rotation or reflection
    if (!ensureFallbackTextures_(renderer, std::max(1, compW_), std::max(1, compH_))) return;
    SDL_FRect rect = {
        baseViewInfo.XRelativeToOrigin(),
        baseViewInfo.YRelativeToOrigin(),
        (float)compW_,
        (float)compH_
    };
    if (pagePhase_ == PagePhase::Crossfading && prevSnapshot_.valid && prevCompA > 0.f) {
        renderSnapshotToFallback_(renderer, font, prevSnapshot_, qrAlphaF, drawQrs);
        SDL::renderCopyF(intermediateTexture_, prevCompA, nullptr, &rect, baseViewInfo, layoutW, layoutH);
    }
    if (newCompA > 0.f) {
        renderSnapshotToFallback_(renderer, font, currentSnapshot_, qrAlphaF, drawQrs);
        SDL::renderCopyF(intermediateTexture_, newCompA, nullptr, &rect, baseViewInfo, layoutW, layoutH);
    }
}

bool ReloadableGlobalHiscores::appendRenderState(uint64_t& hash) const {
    if (quantizeAlpha8(baseViewInfo.Alpha) == 0 && quantizeAlpha8(baseViewInfo.BackgroundAlpha) == 0) {
        hashMixU64(hash, 0x474849535f484944ULL); // hidden ReloadableGlobalHiscores
        hashMixU64(hash, static_cast<uint64_t>(baseViewInfo.Layer));
        return true;
    }
    if (tablesNeedRedraw_ || needsRedraw_ || pagePhase_ != PagePhase::Single || qrPhase_ == QrPhase::FadingIn) {
        return false;
    }
    hashMixU64(hash, 3ULL);
    hashCommonViewInfo(hash, baseViewInfo);
    hashMixU64(hash, reinterpret_cast<uintptr_t>(highScoreTablePtr_.get()));
    hashMixU64(hash, currentSnapshot_.valid ? 1ULL : 0ULL);
    hashMixU64(hash, reinterpret_cast<uintptr_t>(currentSnapshot_.view.get()));
    hashMixU64(hash, static_cast<uint64_t>(currentSnapshot_.startIdx));
    hashMixU64(hash, static_cast<uint64_t>(currentSnapshot_.visibleCount));
    hashMixU64(hash, static_cast<uint64_t>(currentSnapshot_.layouts.size()));
    hashMixU64(hash, reinterpret_cast<uintptr_t>(currentSnapshot_.geom.get()));
    hashMixU64(hash, static_cast<uint64_t>(qrPhase_));
    hashMixU64(hash, static_cast<uint64_t>(gridPageIndex_));
    hashMixU64(hash, lastSeenGlobalRevision_);
    hashMixU64(hash, static_cast<uint64_t>(compW_));
    hashMixU64(hash, static_cast<uint64_t>(compH_));
    hashMixString(hash, cachedIscoredId_);
    hashMixU64(hash, static_cast<uint64_t>(currentSnapshot_.gameIds.size()));
    for (const auto& id : currentSnapshot_.gameIds) {
        hashMixString(hash, id);
    }
    return true;
}
