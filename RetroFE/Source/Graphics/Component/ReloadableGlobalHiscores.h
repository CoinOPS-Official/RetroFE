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
#pragma once

#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <SDL3/SDL.h>

#include "Component.h"
#include "../GeometryBatch.h"
#include "../../Database/GlobalHiScores.h"

class Configuration;
class FontManager;
struct HighScoreView;

class ReloadableGlobalHiscores : public Component {
public:
    ReloadableGlobalHiscores(Configuration& config, std::string textFormat,
        Page& p, int displayOffset,
        FontManager* font,
        float baseColumnPadding, float baseRowPadding);
    ~ReloadableGlobalHiscores() override;

    bool  update(float dt) override;
    void  draw() override;
    void  allocateGraphicsMemory() override;
    void  freeGraphicsMemory() override;
    void  deInitializeFonts() override;
    void  initializeFonts() override;
    bool  appendRenderState(uint64_t& hash) const override;

private:
    enum class PagePhase {
        Single,
        SnapshotPending,
        Crossfading
    };

    enum class QrPhase {
        Hidden,
        WaitingDelay,
        FadingIn,
        Visible
    };

    enum class QrPlacement {
        TopCentered,
        TopRight,
        TopLeft,
        BottomRight,
        BottomLeft,
        BottomCenter,
        RightMiddle,
        LeftMiddle
    };

    struct TableMeasure0 {
        float titleW0 = 0.0f;
        std::vector<float> colW0;
        float maxTableW0 = 0.0f;
        float height0 = 0.0f;
    };

    struct TableLayout {
        int tableIndex = 0;
        float finalScale = 0.0f;
        float ratio = 1.0f;
        float panelW = 0.0f;
        float panelH = 0.0f;
        float anchorX = 0.0f;
        float anchorY = 0.0f;
        float drawX0 = 0.0f;
        float lineH = 0.0f;
        float colPad = 0.0f;
        float titleH = 0.0f;
        float headerH = 0.0f;
        float dataH = 0.0f;
        float titleWidth = 0.0f;
        size_t maxCols = 0;
        std::vector<float> colW;
        std::vector<float> headerWidths;
        std::vector<float> cellWidths; // kRowsPerPage * maxCols, row-major
        SDL_FRect panelRect = { 0,0,0,0 };
        SDL_FRect qrDst{ 0,0,0,0 };
        int       qrSrcW = 0;
        int       qrSrcH = 0;
        bool      qrHave = false;
        bool      qrDstDirty = true;
    };

    struct SnapshotGeomCache {
        RetainedGeometry outline;
        RetainedGeometry fill;
        float originX = 0.0f;
        float originY = 0.0f;
        int layoutW = 0;
        int layoutH = 0;
        int monitor = -1;
        int rot = -1;
        bool mirror = false;
        float containerX = 0.0f;
        float containerY = 0.0f;
        float containerW = 0.0f;
        float containerH = 0.0f;
        uint32_t textColorRgba = 0;
        float letterSpacing = 0.0f;
        FontManager* font = nullptr;
        uint64_t fontGen = 0;
        uint64_t atlasGen = 0;
        bool valid = false;
    };

    struct PageSnapshot {
        std::shared_ptr<const HighScoreView> view;
        std::vector<TableLayout> layouts;
        std::vector<std::string> gameIds;
        int startIdx = 0;
        int visibleCount = 0;
        bool valid = false;
        mutable std::shared_ptr<SnapshotGeomCache> geom;
    };

    struct SnapshotCacheEntry {
        std::string key;
        PageSnapshot snapshot;
        bool gridBaselineValid = false;
        int gridBaselineSlots = 0;
        int gridBaselineCols = 0;
        int gridBaselineRows = 0;
        float gridBaselineCellW = 0.0f;
        float gridBaselineCellH = 0.0f;
        std::vector<float> gridBaselineRowMin;
    };

    struct QrCacheEntry {
        std::string gameId;
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
    };

    float measureTextExact_(FontManager* font, const std::string& text, float scale) const;
    const HighScoreView& currentView_() const;
    void reloadTexture();
    void ensureBaseMeasurements_(FontManager* font);
    void computeGridBaseline_(FontManager* font,
        int totalTables, float compW, float compH,
        float baseScale);

    std::pair<int, int> getQrSizeCached_(const std::string& gameId);
    SDL_Texture* ensureQrTexture_(SDL_Renderer* renderer, const std::string& gameId, int& outW, int& outH);
    void clearQrTextureCache_();
    void invalidateSnapshotCache_();
    uint64_t computeSnapshotAtlasGen_(FontManager* font, const PageSnapshot& snap) const;

    bool drawSnapshotBatched_(SDL_Renderer* renderer, FontManager* font,
        const PageSnapshot& snap, float originX, float originY,
        float pageAlpha, float qrAlphaF, bool drawQrs,
        int layoutW, int layoutH);
    bool ensureFallbackTextures_(SDL_Renderer* renderer, int compositeW, int compositeH);
    void renderSnapshotToFallback_(SDL_Renderer* renderer, FontManager* font,
        const PageSnapshot& snap, float qrAlphaF, bool drawQrs);

    void beginContext_(bool resetQr = true);
    void beginPageFlip_();
    void computeAlphas_(float baseA,
        float& prevCompA, float& newCompA) const;

    // --- Change detection ---
    std::string cachedIscoredId_;
    std::vector<std::string> cachedIds_;
    std::unordered_map<std::string, uint64_t> lastSeenHashes_;
    Item const* lastSelectedItem_ = nullptr;
    uint64_t lastSeenGlobalRevision_ = 0;
    uint64_t lastSeenQrRevision_ = 0;

    // --- Config / Font ---
    FontManager* fontInst_;
    std::string  textFormat_;
    float        baseColumnPadding_;
    float        baseRowPadding_;
    int          displayOffset_;

    // --- State / Resources ---
    bool           wasVisible_ = false;
    bool           tablesNeedRedraw_;
    bool           needsRedraw_;
    std::shared_ptr<const HighScoreView> highScoreTablePtr_;
    std::vector<TableMeasure0> tableMeasures0_;
    bool           measuresValid_ = false;
    std::vector<std::string> currentGameIds_;
    PageSnapshot   currentSnapshot_;
    PageSnapshot   prevSnapshot_;

    // Lazy offscreen fallback targets (only created if rotated/reflected)
    SDL_Texture* tableTexture_;
    SDL_Texture* intermediateTexture_;
    SDL_Texture* prevCompositeTexture_;
    SDL_Texture* crossfadeTexture_;

    // --- Geometry cache ---
    float prevGeomW_;
    float prevGeomH_;
    float prevGeomFont_;
    float prevGeomLetterSpacing_ = 0.f;
    int   compW_;
    int   compH_;

    static constexpr int kRowsPerPage = 10;

    int   gridColsHint_;
    float cellSpacingH_;
    float cellSpacingV_;
    int   gridPageSize_;
    float gridRotatePeriodSec_;

    float gridTimerSec_;
    int   gridPageIndex_;

    int   gridBaselineSlots_;
    int   gridBaselineCols_;
    int   gridBaselineRows_;
    float gridBaselineCellW_;
    float gridBaselineCellH_;
    std::vector<float> gridBaselineRowMin_;
    bool  gridBaselineValid_;

    float reloadDebounceTimer_;
    float reloadDebounceSec_;

    PagePhase pagePhase_;
    float     pageT_;
    float     pageDurationSec_;

    QrPhase   qrPhase_;
    float     qrT_;
    float     qrDelaySec_;
    float     qrFadeSec_;
    QrPlacement qrPlacement_;
    int         qrMarginPx_;

    // Bounded LRU QR texture cache + 24-byte header size cache (zero scroll IMG_Load)
    static constexpr size_t kMaxQrTextureCache = 32;
    std::list<QrCacheEntry> qrTextureLru_;
    std::unordered_map<std::string, std::list<QrCacheEntry>::iterator> qrTextureIndex_;
    std::unordered_map<std::string, std::pair<int, int>> qrHeaderSizeCache_;

    static constexpr size_t kMaxSnapshotCache = 64;
    std::list<SnapshotCacheEntry> snapshotCacheLru_;
    std::unordered_map<std::string, std::list<SnapshotCacheEntry>::iterator> snapshotCacheIndex_;

    std::vector<TableLayout> cachedTableLayouts_;
};
