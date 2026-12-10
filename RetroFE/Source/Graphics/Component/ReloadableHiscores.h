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
#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SDL3/SDL.h>

#include "Component.h"
#include "../Font.h"
#include "../GeometryBatch.h"
#include "../../Collection/Item.h"
#include "../../Database/LocalHiScores.h"
#include "LocalScorePagePlan.h"


class ReloadableHiscores : public Component
{
public:
    ReloadableHiscores(Configuration& config, std::string textFormat, Page& p, int displayOffset, FontManager* font,
        float scrollingSpeed, float startTime, std::string excludedColumns, float baseColumnPadding, float baseRowPadding, size_t maxRows);
    ~ReloadableHiscores() override;
    bool     update(float dt) override;
    void     draw() override;
    void     allocateGraphicsMemory() override;
    void     freeGraphicsMemory() override;
    void     deInitializeFonts() override;
    void     initializeFonts() override;
    bool     appendRenderState(uint64_t& hash) const override;


private:
    float measureTextWidthExact(FontManager* font, const std::string& text, float scale) const;

    struct PagePanel {
        size_t tableIndex = 0;
        std::vector<size_t> visibleColumns;
        std::vector<float> columnWidths;
        std::vector<float> headerWidths;
        std::vector<float> cellWidths; // rowCount * visibleColumns.size(), row-major
        float titleWidth = 0.0f;
        float x = 0.0f;
        float width = 0.0f;
        float startX = 0.0f;
        float colPad = 0.0f;
        float scale = 0.0f;
        float lineStep = 0.0f;
        float headerHeight = 0.0f;
        float rowsHeight = 0.0f;
        float maxScroll = 0.0f;
        size_t rowCount = 0;
        bool reserveTitle = false;
    };

    struct TableMetrics {
        std::vector<size_t> visibleColumns;
        float naturalWidth = 0.0f;
    };

    struct CachedPageGeom {
        RetainedGeometry outline;
        RetainedGeometry fill;
        uint64_t contentVersion = 0;
        float scrollPos = 0.0f;
        float originX = 0.0f;
        float originY = 0.0f;
        float componentHeight = 0.0f;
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
        float extraScale = 0.0f;
        float extraStartY = 0.0f;
        float extraViewW = 0.0f;
        bool valid = false;
    };

    struct LayoutCacheEntry {
        std::string key;
        std::vector<LocalScorePagePlan> pagePlan;
        std::vector<TableMetrics> tableMetrics;
        std::vector<std::vector<PagePanel>> pages; // indexed by pageIndex; built lazily
        std::vector<std::shared_ptr<CachedPageGeom>> pageGeoms; // zero-copy retained vertices for scroll == 0
    };

    struct PreviousPanelState {
        size_t tableIndex = 0;
        std::vector<size_t> visibleColumns;
        std::vector<float> columnWidths;
        float x = 0.0f;
        float width = 0.0f;
        float scale = 0.0f;
        float lineStep = 0.0f;
        float headerHeight = 0.0f;
    };

    const HighScoreView& currentView_() const;
    bool updatePages_(float dt);
    void rebuildPagePlan_();
    void buildCurrentPage_(bool resetPresentation = true);
    void prepareNoDataMetrics_(FontManager* font);
    void freePagePanels_();
    void invalidateLayoutCache_();
    std::string buildLayoutCacheKey_(const std::string& gameKey, uint64_t revision, FontManager* font,
        float viewW, float viewH, float fontSize, float letterSpacing) const;
    void drawPages_();
    uint64_t computePanelsAtlasGen_(FontManager* font) const;
    bool appendPanelsBatched_(GeometryBatch& outlineBatch, GeometryBatch& fillBatch,
        FontManager* font, float originX, float originY, float componentHeight,
        const ViewInfo& view, int layoutW, int layoutH,
        bool filterTransitioning, bool includeTransitioning) const;
    bool drawPanelsBatched_(SDL_Renderer* renderer, FontManager* font,
        float originX, float originY, float componentHeight,
        float alphaScale, const ViewInfo& view, int layoutW, int layoutH,
        bool filterTransitioning, bool includeTransitioning) const;
    void drawPanelsToTarget_(SDL_Renderer* renderer, FontManager* font,
        float componentWidth, float componentHeight, Uint8 alpha,
        bool filterTransitioning, bool includeTransitioning) const;
    bool composePage_(SDL_Renderer* renderer, float width, float height, Uint8 noDataAlpha);
    bool ensureCompositeTexture_(SDL_Renderer* renderer, int width, int height);
    void capturePageTransition_(bool wholePage, const std::vector<size_t>& changedTables = {});
    void beginPageTransition_();
    bool panelGeometryStable_(const std::vector<size_t>& changedTables) const;
    float measureNaturalWidth_(FontManager* font, const HighScoreTableView& table,
        const std::vector<size_t>& columns, float scale) const;
    void cancelTableTransition_();

    // Configuration Parameters
    Configuration& config_;
    FontManager* fontInst_;
    std::string textFormat_;
    std::string excludedColumns_;
    std::unordered_set<std::string> excludedColumnsSet_;
    float baseColumnPadding_;
    float baseRowPadding_;
    int displayOffset_;
    size_t maxRows_;

    // State Variables
    float scrollingSpeed_;
    float currentPosition_;
    float startTime_;
    float waitStartTime_;
    float waitEndTime_;
    size_t currentTableIndex_;
    float tableDisplayTimer_;
    float currentTableDisplayTime_;
    float displayTime_;
    bool needsRedraw_;
    bool tableCrossfading_;
    float tableCrossfadeTimer_;
    float tableCrossfadeDuration_;
    bool showingNoData_;
    float noDataElapsed_;
    bool wasComponentVisible_;

    // Cached Data
    float cachedViewWidth_;
    float cachedViewHeight_ = -1.0f;
    float cachedBaseFontSize_;
    float cachedLetterSpacing_ = 0.f;

    // No-data text metrics (rendered directly without an FBO)
    std::array<float, 3> noDataLineWidths_{};
    float noDataScale_ = 0.0f;
    float noDataLineStep_ = 0.0f;
    float noDataStartY_ = 0.0f;
    float noDataViewWidth_ = 0.0f;

    // Resources
    Item* lastSelectedItem_;
    std::string lastSelectedGame_;
    std::string currentLayoutCacheKey_;
    uint64_t lastRenderedRevision_;
    uint64_t lastSeenGlobalRevision_ = 0;
    std::shared_ptr<const HighScoreView> highScoreTablePtr_;
    std::vector<LocalScorePagePlan> pagePlan_;
    std::vector<PagePanel> pagePanels_;
    std::vector<TableMetrics> tableMetrics_;
    size_t currentPageIndex_ = 0;
    float pageElapsed_ = 0.0f;
    float pageEndPause_ = 0.0f;

    static constexpr size_t kMaxLayoutCacheEntries = 64;
    std::list<LayoutCacheEntry> layoutCacheLru_;
    std::unordered_map<std::string, std::list<LayoutCacheEntry>::iterator> layoutCacheIndex_;
    mutable std::shared_ptr<CachedPageGeom> pageGeomCache_;
    mutable CachedPageGeom noDataGeomCache_;
    uint64_t pageContentVersion_ = 1;

    SDL_Texture* previousTableTexture_;
    std::vector<PreviousPanelState> previousPanelStates_;
    std::unordered_set<size_t> transitioningTableIndices_;
    bool wholePageTransition_ = false;
    SDL_Texture* compositeTexture_;
    int compositeTextureWidth_;
    int compositeTextureHeight_;
    bool compositeValid_ = false;
    float compositeScroll_ = 0.0f;
    Uint8 compositeNoDataAlpha_ = 255;
};
