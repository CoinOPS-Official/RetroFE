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

#include "ReloadableHiscores.h"
#include "../ViewInfo.h"
#include "../../Database/Configuration.h"
#include "../../Database/GlobalOpts.h"
#include "../../Database/HighScoreChange.h"
#include "../../Database/LocalHiScores.h"
#include "../../Utility/Log.h"
#include "../../Utility/Utils.h"
#include "../../SDL.h"
#include "../Font.h"
#include "../GeometryBatch.h"
#include "../TextEngineAtlas.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <sstream>
#include <string_view>
#include <vector>

namespace {
	constexpr float kNoDataHoldSeconds = 3.0f;
	constexpr float kNoDataFadeSeconds = 0.6f;

	const std::array<std::string, 3> kNoDataLines = {
		"LOCAL SCORES NOT AVAILABLE",
		"OR NOT YET SUPPORTED",
		"FOR THIS GAME"
	};

	const HighScoreView& emptyHighScoreView() {
		static const HighScoreView empty;
		return empty;
	}

	LocalScoreQuery localScoreQuery(const Item* item) {
		if (!item) return {};
		return {
			item->name,
			item->mameMachine,
			item->mameSoftwareList,
			item->mameSoftware
		};
	}

	SDL_Color applyAlphaScale(SDL_Color c, float alphaScale) {
		const float clamped = std::clamp(alphaScale, 0.0f, 1.0f);
		c.a = static_cast<Uint8>(std::lround(static_cast<float>(c.a) * clamped));
		return c;
	}
} // namespace

const HighScoreView& ReloadableHiscores::currentView_() const {
	return highScoreTablePtr_ ? *highScoreTablePtr_ : emptyHighScoreView();
}

float ReloadableHiscores::measureTextWidthExact(FontManager* font,
	const std::string& text, float scale) const {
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

ReloadableHiscores::ReloadableHiscores(Configuration& config, std::string textFormat,
	Page& p, int displayOffset, FontManager* font, float scrollingSpeed, float startTime,
	std::string excludedColumns, float baseColumnPadding, float baseRowPadding, size_t maxRows)
	: Component(p)
	, config_(config)
	, fontInst_(font)
	, textFormat_(textFormat)
	, excludedColumns_(excludedColumns)
	, baseColumnPadding_(baseColumnPadding)
	, baseRowPadding_(baseRowPadding)
	, displayOffset_(displayOffset)
	, maxRows_(maxRows)
	, scrollingSpeed_(scrollingSpeed)
	, currentPosition_(0.0f)
	, startTime_(startTime)
	, waitStartTime_(startTime)
	, waitEndTime_(0.0f)
	, currentTableIndex_(0)
	, tableDisplayTimer_(0.0f)
	, currentTableDisplayTime_(0.0f)
	, displayTime_(5.0f)
	, needsRedraw_(true)
	, tableCrossfading_(false)
	, tableCrossfadeTimer_(0.0f)
	, tableCrossfadeDuration_(0.35f)
	, showingNoData_(false)
	, noDataElapsed_(0.0f)
	, wasComponentVisible_(false)
	, cachedViewWidth_(-1.0f)
	, cachedBaseFontSize_(-1.0f)
	, lastSelectedItem_(nullptr)
	, lastSelectedGame_()
	, lastRenderedRevision_(0)
	, previousTableTexture_(nullptr)
	, compositeTexture_(nullptr)
	, compositeTextureWidth_(0)
	, compositeTextureHeight_(0) {
	std::vector<std::string> excludedColumnsVec;
	Utils::listToVector(excludedColumns_, excludedColumnsVec, ',');

	for (auto& colName : excludedColumnsVec) {
		colName = Utils::trimEnds(colName);
		if (!colName.empty()) {
			excludedColumnsSet_.insert(Utils::toLower(colName));
		}
	}

	allocateGraphicsMemory();
}

ReloadableHiscores::~ReloadableHiscores() {
	freeGraphicsMemory();
}

bool ReloadableHiscores::update(float dt) {
	return updatePages_(dt);
}

void ReloadableHiscores::allocateGraphicsMemory() {
	Component::allocateGraphicsMemory();
	invalidateLayoutCache_();
	rebuildPagePlan_();
	buildCurrentPage_();
}

void ReloadableHiscores::freeGraphicsMemory() {
	Component::freeGraphicsMemory();
	lastSelectedItem_ = nullptr;
	lastSelectedGame_.clear();
	currentLayoutCacheKey_.clear();
	highScoreTablePtr_.reset();
	if (previousTableTexture_) { SDL_DestroyTexture(previousTableTexture_); previousTableTexture_ = nullptr; }
	if (compositeTexture_) { SDL_DestroyTexture(compositeTexture_); compositeTexture_ = nullptr; }
	compositeTextureWidth_ = 0;
	compositeTextureHeight_ = 0;
	freePagePanels_();
	invalidateLayoutCache_();
	tableCrossfading_ = false;
	wholePageTransition_ = false;
	previousPanelStates_.clear();
	transitioningTableIndices_.clear();
	showingNoData_ = false;
	noDataElapsed_ = 0.0f;
	wasComponentVisible_ = false;
}

void ReloadableHiscores::deInitializeFonts() {
	invalidateLayoutCache_();
	if (fontInst_) fontInst_->deInitialize();
}

void ReloadableHiscores::initializeFonts() {
	invalidateLayoutCache_();
	if (fontInst_) fontInst_->initialize();
}

void ReloadableHiscores::freePagePanels_() {
	compositeValid_ = false;
	pageGeomCache_.reset();
	++pageContentVersion_;
	pagePanels_.clear();
}

void ReloadableHiscores::invalidateLayoutCache_() {
	layoutCacheIndex_.clear();
	layoutCacheLru_.clear();
	pageGeomCache_.reset();
	noDataGeomCache_.valid = false;
}

uint64_t ReloadableHiscores::computePanelsAtlasGen_(FontManager* font) const {
	if (!font || font->getMaxHeight() <= 0) return 0;
	uint64_t hash = 14695981039346656037ULL;
	auto mix = [&](uint64_t v) {
		hash ^= v;
		hash *= 1099511628211ULL;
	};
	for (const auto& panel : pagePanels_) {
		const float pixelH = panel.scale * font->getMaxHeight();
		const auto* mip = font->getMipLevelForHeight(pixelH);
		if (!mip || mip->height <= 0) continue;
		auto* engine = font->getTextEngineAtlas(mip);
		if (!engine) continue;
		mix(reinterpret_cast<uintptr_t>(engine));
		mix(engine->atlasGeneration());
	}
	return hash;
}

std::string ReloadableHiscores::buildLayoutCacheKey_(const std::string& gameKey, uint64_t revision,
	FontManager* font, float viewW, float viewH, float fontSize, float letterSpacing) const {
	std::ostringstream oss;
	oss << gameKey << '|' << revision << '|' << reinterpret_cast<uintptr_t>(font)
		<< '|' << (font ? font->getMaxHeight() : 0.0f)
		<< '|' << static_cast<int>(std::lround(viewW * 2.0f))
		<< '|' << static_cast<int>(std::lround(viewH * 2.0f))
		<< '|' << static_cast<int>(std::lround(fontSize * 100.0f))
		<< '|' << static_cast<int>(std::lround(letterSpacing * 100.0f));
	return oss.str();
}

float ReloadableHiscores::measureNaturalWidth_(FontManager* font, const HighScoreTableView& table,
	const std::vector<size_t>& columns, float scale) const {
	const float pad = baseColumnPadding_ * font->getMaxHeight() * scale;
	const size_t rowLimit = std::min(table.rows.size(), maxRows_);
	float total = 0.0f;
	for (size_t i = 0; i < columns.size(); ++i) {
		const size_t c = columns[i];
		float widest = c < table.columns.size() ? measureTextWidthExact(font, table.columns[c], scale) : 0.0f;
		for (size_t r = 0; r < rowLimit; ++r) {
			const auto& row = table.rows[r];
			if (c < row.size()) widest = std::max(widest, measureTextWidthExact(font, row[c], scale));
		}
		total += widest + (i + 1 < columns.size() ? pad : 0.0f);
	}
	if (!table.id.empty()) total = std::max(total, measureTextWidthExact(font, table.id, scale));
	return total;
}

void ReloadableHiscores::prepareNoDataMetrics_(FontManager* font) {
	const float viewW = (baseViewInfo.Width > 0 && baseViewInfo.Width < baseViewInfo.MaxWidth)
		? baseViewInfo.Width : baseViewInfo.MaxWidth;
	const float viewH = (baseViewInfo.Height > 0) ? baseViewInfo.Height : 1.0f;
	const float maxH = font->getMaxHeight();
	noDataViewWidth_ = viewW;
	noDataScale_ = (maxH > 0) ? (baseViewInfo.FontSize / static_cast<float>(maxH)) : 1.0f;
	const float drawableHeight = font->getMaxAscent() * noDataScale_;
	const float rowPadding = std::max(1.0f, baseRowPadding_ * drawableHeight);
	noDataLineStep_ = drawableHeight + rowPadding;
	const float totalTextHeight = (drawableHeight * kNoDataLines.size()) + (rowPadding * (kNoDataLines.size() - 1));
	noDataStartY_ = std::max(0.0f, (viewH - totalTextHeight) * 0.5f);
	for (size_t i = 0; i < kNoDataLines.size(); ++i) {
		noDataLineWidths_[i] = measureTextWidthExact(font, kNoDataLines[i], noDataScale_);
	}
	showingNoData_ = true;
	noDataElapsed_ = 0.0f;
}

void ReloadableHiscores::rebuildPagePlan_() {
	pagePlan_.clear();
	tableMetrics_.clear();
	FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
	const float fullW = (baseViewInfo.Width > 0 && baseViewInfo.Width < baseViewInfo.MaxWidth)
		? baseViewInfo.Width : baseViewInfo.MaxWidth;
	cachedViewWidth_ = fullW;
	cachedViewHeight_ = baseViewInfo.ScaledHeight();
	cachedBaseFontSize_ = baseViewInfo.FontSize;
	cachedLetterSpacing_ = baseViewInfo.LetterSpacing;
	const HighScoreView& view = currentView_();
	if (!font || font->getMaxHeight() <= 0 || view.tables.empty()) return;

	const float gap = fullW * 0.04f;
	const float halfW = std::max(1.0f, (fullW - gap) * 0.5f);
	const float baseScale = baseViewInfo.FontSize / font->getMaxHeight();
	std::vector<LocalTableCandidate> candidates;
	candidates.reserve(view.tables.size());
	tableMetrics_.reserve(view.tables.size());

	for (size_t ti = 0; ti < view.tables.size(); ++ti) {
		const auto& table = view.tables[ti];
		size_t maxCols = table.columns.size();
		const size_t rowLimit = std::min(table.rows.size(), maxRows_);
		for (size_t r = 0; r < rowLimit; ++r) maxCols = std::max(maxCols, table.rows[r].size());
		std::vector<size_t> cols;
		for (size_t c = 0; c < maxCols; ++c) {
			const std::string name = c < table.columns.size() ? Utils::toLower(table.columns[c]) : std::string();
			if (name.empty() || excludedColumnsSet_.find(name) == excludedColumnsSet_.end()) cols.push_back(c);
		}
		const float naturalW = measureNaturalWidth_(font, table, cols, baseScale);
		const size_t totalRows = rowLimit;
		const size_t visibleRows = std::min<size_t>(10, totalRows);
		const float baseGlyphH = font->getMaxHeight() * baseScale;
		const float basePadH = baseGlyphH * baseRowPadding_;
		const float targetLines = static_cast<float>(1 + (table.id.empty() ? 0 : 1) + visibleRows);
		const float targetH = targetLines * baseGlyphH + std::max(0.0f, targetLines - 0.5f) * basePadH;
		const float ratio = std::clamp(std::min(halfW / std::max(1.0f, naturalW),
			baseViewInfo.ScaledHeight() / std::max(1.0f, targetH)), 0.0f, 1.0f);
		candidates.push_back({ ti, baseViewInfo.FontSize * ratio, visibleRows, totalRows,
			!cols.empty() && (!table.rows.empty() || !table.columns.empty() || !table.id.empty()) });
		tableMetrics_.push_back({std::move(cols), naturalW});
	}
	pagePlan_ = buildLocalScorePagePlan(candidates);
	currentPageIndex_ = std::min(currentPageIndex_, pagePlan_.empty() ? size_t(0) : pagePlan_.size() - 1);
}

void ReloadableHiscores::buildCurrentPage_(bool resetPresentation) {
	freePagePanels_();
	showingNoData_ = false;
	noDataElapsed_ = 0.0f;
	const HighScoreView& view = currentView_();
	if (pagePlan_.empty() || currentPageIndex_ >= pagePlan_.size()) return;
	FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
	if (!font || font->getMaxHeight() <= 0) return;

	// Check layout cache for prebuilt CPU panels of this page
	if (!currentLayoutCacheKey_.empty()) {
		auto it = layoutCacheIndex_.find(currentLayoutCacheKey_);
		if (it != layoutCacheIndex_.end() && currentPageIndex_ < it->second->pages.size() &&
			!it->second->pages[currentPageIndex_].empty()) {
			pagePanels_ = it->second->pages[currentPageIndex_];
			layoutCacheLru_.splice(layoutCacheLru_.end(), layoutCacheLru_, it->second);
			if (resetPresentation) {
				currentPosition_ = 0.0f;
				pageElapsed_ = 0.0f;
				pageEndPause_ = 0.0f;
				waitStartTime_ = startTime_;
			} else {
				float maximumScroll = 0.0f;
				for (const auto& panel : pagePanels_) maximumScroll = std::max(maximumScroll, panel.maxScroll);
				currentPosition_ = std::min(currentPosition_, maximumScroll);
			}
			if (currentPageIndex_ < it->second->pageGeoms.size() &&
				it->second->pageGeoms[currentPageIndex_] &&
				it->second->pageGeoms[currentPageIndex_]->valid) {
				pageGeomCache_ = it->second->pageGeoms[currentPageIndex_];
			}
			return;
		}
	}

	const auto& plan = pagePlan_[currentPageIndex_];
	const bool paired = plan.tableIndices.size() == 2;
	const float fullW = (baseViewInfo.Width > 0 && baseViewInfo.Width < baseViewInfo.MaxWidth) ? baseViewInfo.Width : baseViewInfo.MaxWidth;
	const float fullH = baseViewInfo.ScaledHeight();
	const float gap = paired ? fullW * 0.04f : 0.0f;
	const float cellW = paired ? (fullW - gap) * 0.5f : fullW;
	const float baseScale = baseViewInfo.FontSize / font->getMaxHeight();
	const bool reserveTitle = std::any_of(plan.tableIndices.begin(), plan.tableIndices.end(),
		[&](size_t i) { return !view.tables[i].id.empty(); });

	float sharedRatio = 1.0f;
	for (size_t ti : plan.tableIndices) {
		const auto& table = view.tables[ti];
		const float naturalW = tableMetrics_[ti].naturalWidth;
		const size_t targetRows = std::min<size_t>(10, std::min(table.rows.size(), maxRows_));
		const float baseGlyphH = font->getMaxHeight() * baseScale;
		const float basePadH = baseGlyphH * baseRowPadding_;
		const float targetLines = static_cast<float>(1 + (reserveTitle ? 1 : 0) + targetRows);
		const float targetH = targetLines * baseGlyphH + std::max(0.0f, targetLines - 0.5f) * basePadH;
		sharedRatio = std::min(sharedRatio, std::min(cellW / std::max(1.0f, naturalW), fullH / std::max(1.0f, targetH)));
	}
	sharedRatio = std::max(1.0f / 64.0f, std::floor(std::clamp(sharedRatio, 0.0f, 1.0f) * 64.0f) / 64.0f);

	for (size_t pi = 0; pi < plan.tableIndices.size(); ++pi) {
		PagePanel panel;
		panel.tableIndex = plan.tableIndices[pi];
		panel.visibleColumns = tableMetrics_[panel.tableIndex].visibleColumns;
		panel.width = cellW;
		panel.x = pi == 0 ? 0.0f : cellW + gap;
		panel.scale = baseScale * sharedRatio;
		panel.reserveTitle = reserveTitle;
		const float glyphH = font->getMaxHeight() * panel.scale;
		panel.lineStep = glyphH * (1.0f + baseRowPadding_);
		panel.headerHeight = panel.lineStep * (1 + (reserveTitle ? 1 : 0));
		const auto& table = view.tables[panel.tableIndex];
		const size_t rowCount = std::min(table.rows.size(), maxRows_);
		panel.rowCount = rowCount;
		const float padH = glyphH * baseRowPadding_;
		panel.rowsHeight = rowCount > 0
			? rowCount * glyphH + (static_cast<float>(rowCount) - 0.5f) * padH
			: 0.0f;
		panel.maxScroll = std::max(0.0f, panel.rowsHeight - std::max(0.0f, fullH - panel.headerHeight));

		const float colPad = baseColumnPadding_ * font->getMaxHeight() * panel.scale;
		panel.colPad = colPad;
		const size_t nCols = panel.visibleColumns.size();
		panel.columnWidths.assign(nCols, 0.0f);
		panel.headerWidths.assign(nCols, 0.0f);
		panel.cellWidths.assign(rowCount * nCols, 0.0f);

		if (!table.id.empty()) {
			panel.titleWidth = measureTextWidthExact(font, table.id, panel.scale);
		}
		for (size_t ci = 0; ci < nCols; ++ci) {
			const size_t c = panel.visibleColumns[ci];
			if (c < table.columns.size()) {
				const float hw = measureTextWidthExact(font, table.columns[c], panel.scale);
				panel.headerWidths[ci] = hw;
				panel.columnWidths[ci] = std::max(panel.columnWidths[ci], hw);
			}
		}
		for (size_t r = 0; r < rowCount; ++r) {
			const auto& row = table.rows[r];
			for (size_t ci = 0; ci < nCols; ++ci) {
				const size_t c = panel.visibleColumns[ci];
				if (c < row.size() && !row[c].empty()) {
					const float cw = measureTextWidthExact(font, row[c], panel.scale);
					panel.cellWidths[r * nCols + ci] = cw;
					panel.columnWidths[ci] = std::max(panel.columnWidths[ci], cw);
				}
			}
		}

		float colsW = std::accumulate(panel.columnWidths.begin(), panel.columnWidths.end(), 0.0f);
		if (nCols > 1) colsW += colPad * static_cast<float>(nCols - 1);
		panel.startX = std::max(0.0f, (cellW - colsW) * 0.5f);

		pagePanels_.push_back(std::move(panel));
	}

	if (!currentLayoutCacheKey_.empty()) {
		auto it = layoutCacheIndex_.find(currentLayoutCacheKey_);
		if (it != layoutCacheIndex_.end()) {
			if (it->second->pages.size() < pagePlan_.size()) {
				it->second->pages.resize(pagePlan_.size());
			}
			if (currentPageIndex_ < it->second->pages.size()) {
				it->second->pages[currentPageIndex_] = pagePanels_;
			}
			if (it->second->pageGeoms.size() < pagePlan_.size()) {
				it->second->pageGeoms.resize(pagePlan_.size());
			}
			if (currentPageIndex_ < it->second->pageGeoms.size()) {
				it->second->pageGeoms[currentPageIndex_].reset();
			}
		}
	}

	if (resetPresentation) {
		currentPosition_ = 0.0f;
		pageElapsed_ = 0.0f;
		pageEndPause_ = 0.0f;
		waitStartTime_ = startTime_;
	}
	else {
		float maximumScroll = 0.0f;
		for (const auto& panel : pagePanels_) maximumScroll = std::max(maximumScroll, panel.maxScroll);
		currentPosition_ = std::min(currentPosition_, maximumScroll);
	}
}

void ReloadableHiscores::cancelTableTransition_() {
	tableCrossfading_ = false;
	tableCrossfadeTimer_ = 0.0f;
	wholePageTransition_ = false;
	previousPanelStates_.clear();
	transitioningTableIndices_.clear();
	if (previousTableTexture_) {
		SDL_DestroyTexture(previousTableTexture_);
		previousTableTexture_ = nullptr;
	}
}

void ReloadableHiscores::drawPanelsToTarget_(SDL_Renderer* renderer, FontManager* font,
	float /*componentWidth*/, float componentHeight, Uint8 alpha,
	bool filterTransitioning, bool includeTransitioning) const {
	if (!renderer || !font || font->getMaxHeight() <= 0 || pagePanels_.empty()) return;
	const HighScoreView& view = currentView_();
	GeometryBatch outlineBatch;
	GeometryBatch fillBatch;
	const SDL_Color drawColor = applyAlphaScale(baseViewInfo.textColor, static_cast<float>(alpha) / 255.0f);

	for (const auto& panel : pagePanels_) {
		if (panel.tableIndex >= view.tables.size()) continue;
		if (filterTransitioning) {
			const bool isTransitioning = transitioningTableIndices_.find(panel.tableIndex) != transitioningTableIndices_.end();
			if (isTransitioning != includeTransitioning) continue;
		}
		const auto& table = view.tables[panel.tableIndex];
		const float pixelH = panel.scale * font->getMaxHeight();
		const auto* mip = font->getMipLevelForHeight(pixelH);
		if (!mip || mip->height <= 0) continue;
		auto* engine = font->getTextEngineAtlas(mip);
		if (!engine) continue;
		const float k = pixelH / mip->height;
		const size_t nCols = panel.visibleColumns.size();

		// Title & column headers
		if (!table.id.empty()) {
			engine->append(outlineBatch, fillBatch, table.id,
				panel.x + (panel.width - panel.titleWidth) * 0.5f, 0.0f,
				k, drawColor, k < 1.f, baseViewInfo.LetterSpacing);
		}
		float hx = panel.x + panel.startX;
		const float hy = std::round(panel.reserveTitle ? panel.lineStep : 0.0f);
		for (size_t ci = 0; ci < nCols; ++ci) {
			const size_t c = panel.visibleColumns[ci];
			if (c < table.columns.size() && !table.columns[c].empty()) {
				engine->append(outlineBatch, fillBatch, table.columns[c],
					hx + (panel.columnWidths[ci] - panel.headerWidths[ci]) * 0.5f, hy,
					k, drawColor, k < 1.f, baseViewInfo.LetterSpacing);
			}
			hx += panel.columnWidths[ci] + panel.colPad;
		}

		// Flush headers before setting row clip
		outlineBatch.flush();
		fillBatch.flush();

		const float viewport = std::max(0.0f, componentHeight - panel.headerHeight);
		const float scroll = panel.maxScroll > 0.0f ? std::min(currentPosition_, panel.maxScroll) : 0.0f;
		if (viewport <= 0.0f || panel.rowCount == 0 || panel.lineStep <= 0.0f) continue;

		const size_t firstRow = static_cast<size_t>(std::max(0.0f, std::floor(scroll / panel.lineStep)));
		const size_t endRow = std::min(panel.rowCount,
			static_cast<size_t>(std::ceil((scroll + viewport) / panel.lineStep)) + 1);
		if (firstRow >= endRow) continue;

		SDL_Rect rowClip{
			static_cast<int>(std::floor(panel.x)),
			static_cast<int>(std::floor(panel.headerHeight)),
			std::max(1, static_cast<int>(std::ceil(panel.width))),
			std::max(1, static_cast<int>(std::ceil(viewport)))
		};
		SDL_SetRenderClipRect(renderer, &rowClip);
		for (size_t r = firstRow; r < endRow; ++r) {
			const auto& row = table.rows[r];
			float x = panel.x + panel.startX;
			const float y = std::round(panel.headerHeight + panel.lineStep * static_cast<float>(r) - scroll);
			for (size_t ci = 0; ci < nCols; ++ci) {
				const size_t c = panel.visibleColumns[ci];
				if (c < row.size() && !row[c].empty()) {
					const float cw = panel.cellWidths[r * nCols + ci];
					engine->append(outlineBatch, fillBatch, row[c],
						x + (panel.columnWidths[ci] - cw) * 0.5f, y,
						k, drawColor, k < 1.f, baseViewInfo.LetterSpacing);
				}
				x += panel.columnWidths[ci] + panel.colPad;
			}
		}
		outlineBatch.flush();
		fillBatch.flush();
		SDL_SetRenderClipRect(renderer, nullptr);
	}
}

bool ReloadableHiscores::appendPanelsBatched_(GeometryBatch& outlineBatch, GeometryBatch& fillBatch,
	FontManager* font, float originX, float originY, float componentHeight,
	const ViewInfo& view, int layoutW, int layoutH,
	bool filterTransitioning, bool includeTransitioning) const {
	if (!font || font->getMaxHeight() <= 0 || pagePanels_.empty()) return true;
	const HighScoreView& hv = currentView_();

	for (const auto& panel : pagePanels_) {
		if (panel.tableIndex >= hv.tables.size()) continue;
		if (filterTransitioning) {
			const bool isTransitioning = transitioningTableIndices_.find(panel.tableIndex) != transitioningTableIndices_.end();
			if (isTransitioning != includeTransitioning) continue;
		}
		const auto& table = hv.tables[panel.tableIndex];
		const float pixelH = panel.scale * font->getMaxHeight();
		const auto* mip = font->getMipLevelForHeight(pixelH);
		if (!mip || mip->height <= 0) continue;
		auto* engine = font->getTextEngineAtlas(mip);
		if (!engine) continue;
		const float k = pixelH / mip->height;
		const size_t nCols = panel.visibleColumns.size();

		const SDL_FRect headerClip{ originX + panel.x, originY, panel.width, std::max(1.0f, panel.headerHeight) };
		if (!table.id.empty()) {
			if (!engine->appendTransformed(outlineBatch, fillBatch, table.id,
				originX + panel.x + (panel.width - panel.titleWidth) * 0.5f, originY,
				k, view.textColor, view, layoutW, layoutH, &headerClip, k < 1.f)) {
				return false;
			}
		}
		float hx = originX + panel.x + panel.startX;
		const float hy = originY + std::round(panel.reserveTitle ? panel.lineStep : 0.0f);
		for (size_t ci = 0; ci < nCols; ++ci) {
			const size_t c = panel.visibleColumns[ci];
			if (c < table.columns.size() && !table.columns[c].empty()) {
				if (!engine->appendTransformed(outlineBatch, fillBatch, table.columns[c],
					hx + (panel.columnWidths[ci] - panel.headerWidths[ci]) * 0.5f, hy,
					k, view.textColor, view, layoutW, layoutH, &headerClip, k < 1.f)) {
					return false;
				}
			}
			hx += panel.columnWidths[ci] + panel.colPad;
		}

		const float viewport = std::max(0.0f, componentHeight - panel.headerHeight);
		const float scroll = panel.maxScroll > 0.0f ? std::min(currentPosition_, panel.maxScroll) : 0.0f;
		if (viewport <= 0.0f || panel.rowCount == 0 || panel.lineStep <= 0.0f) continue;

		const size_t firstRow = static_cast<size_t>(std::max(0.0f, std::floor(scroll / panel.lineStep)));
		const size_t endRow = std::min(panel.rowCount,
			static_cast<size_t>(std::ceil((scroll + viewport) / panel.lineStep)) + 1);
		if (firstRow >= endRow) continue;

		const SDL_FRect rowClip{ originX + panel.x, originY + panel.headerHeight, panel.width, viewport };
		for (size_t r = firstRow; r < endRow; ++r) {
			const auto& row = table.rows[r];
			float x = originX + panel.x + panel.startX;
			const float y = originY + panel.headerHeight + std::round(panel.lineStep * static_cast<float>(r) - scroll);
			for (size_t ci = 0; ci < nCols; ++ci) {
				const size_t c = panel.visibleColumns[ci];
				if (c < row.size() && !row[c].empty()) {
					const float cw = panel.cellWidths[r * nCols + ci];
					if (!engine->appendTransformed(outlineBatch, fillBatch, row[c],
						x + (panel.columnWidths[ci] - cw) * 0.5f, y,
						k, view.textColor, view, layoutW, layoutH, &rowClip, k < 1.f)) {
						return false;
					}
				}
				x += panel.columnWidths[ci] + panel.colPad;
			}
		}
	}
	return true;
}

bool ReloadableHiscores::drawPanelsBatched_(SDL_Renderer* renderer, FontManager* font,
	float originX, float originY, float componentHeight,
	float alphaScale, const ViewInfo& view, int layoutW, int layoutH,
	bool filterTransitioning, bool includeTransitioning) const {
	if (!renderer || !font || font->getMaxHeight() <= 0 || pagePanels_.empty()) return true;
	GeometryBatch outlineBatch;
	GeometryBatch fillBatch;
	(void)alphaScale;
	if (!appendPanelsBatched_(outlineBatch, fillBatch, font, originX, originY, componentHeight,
		view, layoutW, layoutH, filterTransitioning, includeTransitioning)) {
		return false;
	}
	if (!outlineBatch.flush()) return false;
	if (!fillBatch.flush()) return false;
	return true;
}

void ReloadableHiscores::capturePageTransition_(
	bool wholePage,
	const std::vector<size_t>& changedTables) {
	if (pagePanels_.empty()) return;
	SDL_Renderer* renderer = SDL::getRenderer(baseViewInfo.Monitor);
	FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
	if (!renderer || !font) return;
	cancelTableTransition_();
	previousPanelStates_.reserve(pagePanels_.size());
	for (const auto& panel : pagePanels_) {
		previousPanelStates_.push_back({
			panel.tableIndex,
			panel.visibleColumns,
			panel.columnWidths,
			panel.x,
			panel.width,
			panel.scale,
			panel.lineStep,
			panel.headerHeight
		});
	}
	transitioningTableIndices_.insert(changedTables.begin(), changedTables.end());
	wholePageTransition_ = wholePage;
	const float componentWidth = (baseViewInfo.Width > 0 && baseViewInfo.Width < baseViewInfo.MaxWidth)
		? baseViewInfo.Width : baseViewInfo.MaxWidth;
	const float componentHeight = baseViewInfo.ScaledHeight();
	const int width = std::max(1, static_cast<int>(std::ceil(componentWidth)));
	const int height = std::max(1, static_cast<int>(std::ceil(componentHeight)));
	previousTableTexture_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
		SDL_TEXTUREACCESS_TARGET, width, height);
	if (!previousTableTexture_) {
		cancelTableTransition_();
		return;
	}
	SDL_SetTextureBlendMode(previousTableTexture_, SDL_BLENDMODE_BLEND);
	SDL_Texture* oldTarget = SDL_GetRenderTarget(renderer);
	SDL_SetRenderTarget(renderer, previousTableTexture_);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	drawPanelsToTarget_(renderer, font, componentWidth, componentHeight, 255, false, false);
	SDL_SetRenderTarget(renderer, oldTarget);
	tableCrossfading_ = true;
	tableCrossfadeTimer_ = 0.0f;
}

void ReloadableHiscores::beginPageTransition_() {
	capturePageTransition_(true);
}

bool ReloadableHiscores::panelGeometryStable_(const std::vector<size_t>& changedTables) const {
	if (previousPanelStates_.size() != pagePanels_.size()) return false;
	const std::unordered_set<size_t> changed(changedTables.begin(), changedTables.end());
	const auto closeEnough = [](float lhs, float rhs) { return std::abs(lhs - rhs) <= 0.01f; };
	for (const auto& previous : previousPanelStates_) {
		auto current = std::find_if(pagePanels_.begin(), pagePanels_.end(), [&](const PagePanel& panel) {
			return panel.tableIndex == previous.tableIndex;
		});
		if (current == pagePanels_.end()) return false;
		if (!closeEnough(previous.x, current->x) || !closeEnough(previous.width, current->width)) {
			return false;
		}
		if (changed.find(previous.tableIndex) != changed.end()) continue;
		if (!closeEnough(previous.scale, current->scale) ||
			!closeEnough(previous.lineStep, current->lineStep) ||
			!closeEnough(previous.headerHeight, current->headerHeight) ||
			previous.visibleColumns != current->visibleColumns ||
			previous.columnWidths.size() != current->columnWidths.size()) {
			return false;
		}
		for (size_t column = 0; column < previous.columnWidths.size(); ++column) {
			if (!closeEnough(previous.columnWidths[column], current->columnWidths[column])) return false;
		}
	}
	return true;
}

bool ReloadableHiscores::updatePages_(float dt) {
	const bool componentDone = Component::update(dt);
	if (baseViewInfo.Alpha <= 0.0f) {
		if (wasComponentVisible_ || !pagePanels_.empty() || highScoreTablePtr_ ||
			showingNoData_ || lastSelectedItem_ != nullptr || !lastSelectedGame_.empty() ||
			tableCrossfading_) {
			freePagePanels_();
			highScoreTablePtr_.reset();
			pagePlan_.clear();
			tableMetrics_.clear();
			currentPageIndex_ = 0;
			currentPosition_ = 0.0f;
			waitStartTime_ = startTime_;
			waitEndTime_ = 0.0f;
			pageElapsed_ = 0.0f;
			pageEndPause_ = 0.0f;
			tableDisplayTimer_ = 0.0f;
			showingNoData_ = false;
			noDataElapsed_ = 0.0f;
			lastSelectedItem_ = nullptr;
			lastSelectedGame_.clear();
			currentLayoutCacheKey_.clear();
			lastRenderedRevision_ = 0;
			cancelTableTransition_();
			compositeValid_ = false;
			needsRedraw_ = true;
		}
		wasComponentVisible_ = false;
		return componentDone;
	}

	Item* selected = page.getSelectedItem(displayOffset_);
	const std::string_view selectedGame = selected ? std::string_view(selected->name) : std::string_view{};
	const bool selectionEvent = newItemSelected || (newScrollItemSelected && getMenuScrollReload());
	const bool selectionChanged = selected != lastSelectedItem_ ||
		selectedGame != lastSelectedGame_ || selectionEvent;

	const float currentWidth = (baseViewInfo.Width > 0 && baseViewInfo.Width < baseViewInfo.MaxWidth)
		? baseViewInfo.Width : baseViewInfo.MaxWidth;
	const float currentHeight = baseViewInfo.ScaledHeight();
	const bool geometryChanged =
		std::abs(currentWidth - cachedViewWidth_) > 0.5f ||
		std::abs(currentHeight - cachedViewHeight_) > 0.5f ||
		std::abs(baseViewInfo.FontSize - cachedBaseFontSize_) > 0.01f ||
		std::abs(baseViewInfo.LetterSpacing - cachedLetterSpacing_) > 0.01f;

	// Fast-path: zero mutex locks / definition lookups on unchanged frames
	const uint64_t globalRev = LocalHiScores::getInstance().getGlobalRevision();
	bool revisionChanged = false;
	uint64_t revision = lastRenderedRevision_;
	if (!selected) {
		revision = 0;
		revisionChanged = (revision != lastRenderedRevision_);
	} else if (!selectionChanged && globalRev != lastSeenGlobalRevision_) {
		revision = LocalHiScores::getInstance().getRevision(localScoreQuery(selected));
		revisionChanged = (revision != lastRenderedRevision_);
	}
	lastSeenGlobalRevision_ = globalRev;

	if (selectionChanged || revisionChanged || geometryChanged) {
		const bool presentationOnlyRefresh = selected && revisionChanged &&
			!selectionChanged && !geometryChanged;
		std::shared_ptr<const HighScoreView> previousViewPtr;
		const float previousPosition = currentPosition_;
		std::vector<size_t> previousPageTables;
		if (presentationOnlyRefresh && currentPageIndex_ < pagePlan_.size()) {
			previousPageTables = pagePlan_[currentPageIndex_].tableIndices;
		}
		const size_t previousAnchor = previousPageTables.empty()
			? std::numeric_limits<size_t>::max()
			: previousPageTables.front();

		lastSelectedItem_ = selected;
		lastSelectedGame_ = selectedGame;
		if (selectionChanged) {
			currentPageIndex_ = 0;
		}

		LocalHiScores::SharedHighScoreSnapshot snapshot;
		if (selected) {
			snapshot = LocalHiScores::getInstance().getSharedTable(localScoreQuery(selected));
			lastRenderedRevision_ = snapshot.revision;
		} else {
			lastRenderedRevision_ = 0;
		}

		if (presentationOnlyRefresh) previousViewPtr = highScoreTablePtr_;
		const HighScoreView& previousView = previousViewPtr ? *previousViewPtr : emptyHighScoreView();
		const HighScoreView& nextView = snapshot.view ? *snapshot.view : emptyHighScoreView();

		const HighScoreViewChange change = presentationOnlyRefresh
			? compareHighScoreViews(previousView, nextView) : HighScoreViewChange{};
		HighScoreViewChange transitionChange = change;
		if (!change.structureChanged) {
			transitionChange.changedTableIndices.erase(
				std::remove_if(
					transitionChange.changedTableIndices.begin(),
					transitionChange.changedTableIndices.end(),
					[&](size_t tableIndex) {
						return tableIndex < previousView.tables.size() &&
							tableIndex < nextView.tables.size() &&
							highScoreTableChangeIsRowLocal(
								previousView.tables[tableIndex], nextView.tables[tableIndex]);
					}),
				transitionChange.changedTableIndices.end());
		}
		const bool continuingTransition = tableCrossfading_;
		if (presentationOnlyRefresh && change.anyChange() && !continuingTransition) {
			capturePageTransition_(transitionChange.structureChanged, transitionChange.changedTableIndices);
		}
		else if (!presentationOnlyRefresh) {
			cancelTableTransition_();
		}

		highScoreTablePtr_ = std::move(snapshot.view);
		FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
		currentLayoutCacheKey_ = selected
			? buildLayoutCacheKey_(lastSelectedGame_, lastRenderedRevision_, font,
				currentWidth, currentHeight, baseViewInfo.FontSize, baseViewInfo.LetterSpacing)
			: std::string();

		bool cacheHit = false;
		if (!presentationOnlyRefresh && !currentLayoutCacheKey_.empty()) {
			auto it = layoutCacheIndex_.find(currentLayoutCacheKey_);
			if (it != layoutCacheIndex_.end()) {
				pagePlan_ = it->second->pagePlan;
				tableMetrics_ = it->second->tableMetrics;
				cachedViewWidth_ = currentWidth;
				cachedViewHeight_ = currentHeight;
				cachedBaseFontSize_ = baseViewInfo.FontSize;
				cachedLetterSpacing_ = baseViewInfo.LetterSpacing;
				currentPageIndex_ = std::min(currentPageIndex_, pagePlan_.empty() ? size_t(0) : pagePlan_.size() - 1);
				layoutCacheLru_.splice(layoutCacheLru_.end(), layoutCacheLru_, it->second);
				cacheHit = true;
			}
		}

		if (!cacheHit) {
			rebuildPagePlan_();
			if (!currentLayoutCacheKey_.empty() && font && font->getMaxHeight() > 0) {
				if (layoutCacheLru_.size() >= kMaxLayoutCacheEntries) {
					layoutCacheIndex_.erase(layoutCacheLru_.front().key);
					layoutCacheLru_.pop_front();
				}
				LayoutCacheEntry entry;
				entry.key = currentLayoutCacheKey_;
				entry.pagePlan = pagePlan_;
				entry.tableMetrics = tableMetrics_;
				entry.pages.resize(pagePlan_.size());
				auto it = layoutCacheIndex_.find(currentLayoutCacheKey_);
				if (it != layoutCacheIndex_.end()) {
					*it->second = std::move(entry);
					layoutCacheLru_.splice(layoutCacheLru_.end(), layoutCacheLru_, it->second);
				} else {
					layoutCacheLru_.push_back(std::move(entry));
					layoutCacheIndex_[currentLayoutCacheKey_] = std::prev(layoutCacheLru_.end());
				}
			}
		}

		std::optional<size_t> currentAnchor;
		if (presentationOnlyRefresh && previousAnchor < previousView.tables.size()) {
			currentAnchor = findCorrespondingHighScoreTable(
				previousView.tables[previousAnchor], currentView_(), previousAnchor);
		}
		if (currentAnchor) {
			for (size_t pageIndex = 0; pageIndex < pagePlan_.size(); ++pageIndex) {
				const auto& tables = pagePlan_[pageIndex].tableIndices;
				if (std::find(tables.begin(), tables.end(), *currentAnchor) != tables.end()) {
					currentPageIndex_ = pageIndex;
					break;
				}
			}
		}
		buildCurrentPage_(!presentationOnlyRefresh);

		if (presentationOnlyRefresh) {
			const std::vector<size_t> currentPageTables = currentPageIndex_ < pagePlan_.size()
				? pagePlan_[currentPageIndex_].tableIndices
				: std::vector<size_t>{};
			const bool stableScrollPosition =
				std::abs(previousPosition - currentPosition_) <= 0.01f;
			const bool stableDirectGeometry = panelGeometryStable_({});
			const bool rowLocalOnly = change.anyChange() && !transitionChange.anyChange();
			const HighScoreTransitionScope scope = rowLocalOnly
				? (previousPageTables == currentPageTables &&
					stableDirectGeometry && stableScrollPosition
						? HighScoreTransitionScope::None
						: HighScoreTransitionScope::WholePage)
				: chooseHighScoreTransitionScope(
					transitionChange,
					previousPageTables,
					currentPageTables,
					panelGeometryStable_(change.changedTableIndices),
					stableScrollPosition);
			if (scope == HighScoreTransitionScope::None) {
				if (!continuingTransition) cancelTableTransition_();
			}
			else if (scope == HighScoreTransitionScope::WholePage) {
				wholePageTransition_ = true;
				transitioningTableIndices_.clear();
			}
			else {
				if (!wholePageTransition_) {
					transitioningTableIndices_.insert(
						transitionChange.changedTableIndices.begin(),
						transitionChange.changedTableIndices.end());
				}
			}
		}
		newItemSelected = false;
		newScrollItemSelected = false;

		if (pagePlan_.empty()) {
			if (font && font->getMaxHeight() > 0) {
				prepareNoDataMetrics_(font);
			}
		}
	}

	if (!wasComponentVisible_ && showingNoData_) {
		noDataElapsed_ = 0.0f;
	}
	wasComponentVisible_ = true;

	if (tableCrossfading_) {
		tableCrossfadeTimer_ += dt;
		if (tableCrossfadeTimer_ >= tableCrossfadeDuration_) {
			cancelTableTransition_();
		}
	}

	if (pagePanels_.empty()) {
		if (showingNoData_) {
			noDataElapsed_ += dt;
		}
		return componentDone;
	}

	if (waitStartTime_ > 0.0f) {
		waitStartTime_ = std::max(0.0f, waitStartTime_ - dt);
		return componentDone;
	}

	float maxScroll = 0.0f;
	for (const auto& panel : pagePanels_) {
		maxScroll = std::max(maxScroll, panel.maxScroll);
	}

	bool advance = false;
	if (maxScroll > 0.0f) {
		if (currentPosition_ < maxScroll) {
			currentPosition_ = std::min(maxScroll, currentPosition_ + scrollingSpeed_ * dt);
		}
		else {
			pageEndPause_ += dt;
			advance = pageEndPause_ >= startTime_;
		}
	}
	else {
		pageElapsed_ += dt;
		advance = pageElapsed_ >= displayTime_;
	}

	if (advance) {
		if (pagePlan_.size() > 1) {
			beginPageTransition_();
			currentPageIndex_ = (currentPageIndex_ + 1) % pagePlan_.size();
			buildCurrentPage_();
		}
		else if (maxScroll > 0.0f) {
			beginPageTransition_();
			buildCurrentPage_();
		}
		else {
			currentPosition_ = 0.0f;
			pageElapsed_ = 0.0f;
			pageEndPause_ = 0.0f;
			waitStartTime_ = startTime_;
		}
	}

	return componentDone;
}

bool ReloadableHiscores::ensureCompositeTexture_(
	SDL_Renderer* renderer,
	int width,
	int height) {

	if (!renderer || width <= 0 || height <= 0) {
		return false;
	}

	if (compositeTexture_ &&
		compositeTextureWidth_ == width &&
		compositeTextureHeight_ == height)
	{
		return true;
	}

	SDL_Texture* replacement =
		SDL_CreateTexture(
			renderer,
			SDL_PIXELFORMAT_RGBA8888,
			SDL_TEXTUREACCESS_TARGET,
			width,
			height
		);

	if (!replacement) {
		LOG_ERROR(
			"ReloadableHiscores",
			"Failed to create foreground composite texture: " +
			std::string(SDL_GetError())
		);
		return false;
	}

	SDL_SetTextureBlendMode(replacement, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(replacement, SDL_SCALEMODE_LINEAR);

	if (compositeTexture_) {
		SDL_DestroyTexture(compositeTexture_);
	}

	compositeTexture_ = replacement;
	compositeValid_ = false;
	compositeTextureWidth_ = width;
	compositeTextureHeight_ = height;
	return true;
}

void ReloadableHiscores::drawPages_() {
	Component::draw();

	if (baseViewInfo.Alpha <= 0.0f) {
		return;
	}

	SDL_Renderer* renderer = SDL::getRenderer(baseViewInfo.Monitor);
	FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
	if (!renderer || !font || font->getMaxHeight() <= 0) {
		return;
	}

	const float componentWidth =
		(baseViewInfo.Width > 0.0f &&
			baseViewInfo.Width < baseViewInfo.MaxWidth)
		? baseViewInfo.Width
		: baseViewInfo.MaxWidth;

	const float componentHeight = baseViewInfo.ScaledHeight();

	if (!std::isfinite(componentWidth) ||
		!std::isfinite(componentHeight) ||
		componentWidth <= 0.0f ||
		componentHeight <= 0.0f)
	{
		return;
	}

	float noDataOpacity = 1.0f;
	if (pagePanels_.empty()) {
		if (!showingNoData_) return;
		if (noDataElapsed_ > kNoDataHoldSeconds) {
			noDataOpacity = 1.0f - std::clamp(
				(noDataElapsed_ - kNoDataHoldSeconds) / kNoDataFadeSeconds,
				0.0f, 1.0f);
		}
		if (noDataOpacity <= 0.0f) return;
	}

	const int layoutW = page.getLayoutWidthByMonitor(baseViewInfo.Monitor);
	const int layoutH = page.getLayoutHeightByMonitor(baseViewInfo.Monitor);
	const bool canDrawDirect =
		(std::abs(baseViewInfo.Angle) <= 0.001f) && !baseViewInfo.hasReflection;

	// Fast direct-from-atlas batched path (zero FBO switches, zero per-game texture allocs)
	if (canDrawDirect) {
		const float originX = baseViewInfo.XRelativeToOrigin();
		const float originY = baseViewInfo.YRelativeToOrigin();
		const int monitor = baseViewInfo.Monitor;
		const int rot = SDL::getRotation(monitor);
		const bool mirror = SDL::isMirrorEnabled(monitor);
		const uint32_t textColorRgba =
			(static_cast<uint32_t>(baseViewInfo.textColor.r) << 24) |
			(static_cast<uint32_t>(baseViewInfo.textColor.g) << 16) |
			(static_cast<uint32_t>(baseViewInfo.textColor.b) << 8) |
			static_cast<uint32_t>(baseViewInfo.textColor.a);
		const uint64_t fontGen = font->getResourceGeneration();

		if (pagePanels_.empty()) {
			const float targetPixelHeight = noDataScale_ * font->getMaxHeight();
			const auto* mip = font->getMipLevelForHeight(targetPixelHeight);
			if (!mip || mip->height <= 0) return;
			auto* engine = font->getTextEngineAtlas(mip);
			if (!engine) return;
			const float mipRelativeScale = targetPixelHeight / mip->height;
			const uint64_t atlasGen = engine->atlasGeneration();

			const bool noDataHit = noDataGeomCache_.valid &&
				noDataGeomCache_.originX == originX &&
				noDataGeomCache_.originY == originY &&
				noDataGeomCache_.layoutW == layoutW &&
				noDataGeomCache_.layoutH == layoutH &&
				noDataGeomCache_.monitor == monitor &&
				noDataGeomCache_.rot == rot &&
				noDataGeomCache_.mirror == mirror &&
				noDataGeomCache_.containerX == baseViewInfo.ContainerX &&
				noDataGeomCache_.containerY == baseViewInfo.ContainerY &&
				noDataGeomCache_.containerW == baseViewInfo.ContainerWidth &&
				noDataGeomCache_.containerH == baseViewInfo.ContainerHeight &&
				noDataGeomCache_.textColorRgba == textColorRgba &&
				noDataGeomCache_.letterSpacing == baseViewInfo.LetterSpacing &&
				noDataGeomCache_.font == font &&
				noDataGeomCache_.fontGen == fontGen &&
				noDataGeomCache_.atlasGen == atlasGen &&
				noDataGeomCache_.extraScale == noDataScale_ &&
				noDataGeomCache_.extraStartY == noDataStartY_ &&
				noDataGeomCache_.extraViewW == noDataViewWidth_;

			if (!noDataHit) {
				ViewInfo textView = baseViewInfo;
				textView.Alpha = 1.0f;
				textView.ImageWidth = 0.0f;
				textView.ImageHeight = 0.0f;

				uint64_t builtGen = atlasGen;
				for (int attempt = 0; attempt < 2; ++attempt) {
					noDataGeomCache_.outline.clear();
					noDataGeomCache_.fill.clear();
					GeometryBatch outlineBatch(&noDataGeomCache_.outline);
					GeometryBatch fillBatch(&noDataGeomCache_.fill);
					float y = originY + noDataStartY_;
					for (size_t i = 0; i < kNoDataLines.size(); ++i) {
						const float x = originX + std::max(0.0f, (noDataViewWidth_ - noDataLineWidths_[i]) * 0.5f);
						engine->appendTransformed(outlineBatch, fillBatch, kNoDataLines[i],
							x, std::round(y), mipRelativeScale, baseViewInfo.textColor,
							textView, layoutW, layoutH, nullptr, mipRelativeScale < 1.f);
						y += noDataLineStep_;
					}
					outlineBatch.flush();
					fillBatch.flush();
					const uint64_t afterGen = engine->atlasGeneration();
					if (afterGen == builtGen || attempt == 1) {
						builtGen = afterGen;
						break;
					}
					builtGen = afterGen;
				}
				noDataGeomCache_.originX = originX;
				noDataGeomCache_.originY = originY;
				noDataGeomCache_.layoutW = layoutW;
				noDataGeomCache_.layoutH = layoutH;
				noDataGeomCache_.monitor = monitor;
				noDataGeomCache_.rot = rot;
				noDataGeomCache_.mirror = mirror;
				noDataGeomCache_.containerX = baseViewInfo.ContainerX;
				noDataGeomCache_.containerY = baseViewInfo.ContainerY;
				noDataGeomCache_.containerW = baseViewInfo.ContainerWidth;
				noDataGeomCache_.containerH = baseViewInfo.ContainerHeight;
				noDataGeomCache_.textColorRgba = textColorRgba;
				noDataGeomCache_.letterSpacing = baseViewInfo.LetterSpacing;
				noDataGeomCache_.font = font;
				noDataGeomCache_.fontGen = fontGen;
				noDataGeomCache_.atlasGen = builtGen;
				noDataGeomCache_.extraScale = noDataScale_;
				noDataGeomCache_.extraStartY = noDataStartY_;
				noDataGeomCache_.extraViewW = noDataViewWidth_;
				noDataGeomCache_.valid = true;
			}
			const float effectiveAlpha = baseViewInfo.Alpha * noDataOpacity;
			noDataGeomCache_.outline.draw(effectiveAlpha);
			noDataGeomCache_.fill.draw(effectiveAlpha);
			return;
		}

		if (tableCrossfading_ && previousTableTexture_) {
			const float fade = tableCrossfadeDuration_ > 0.0f
				? std::clamp(tableCrossfadeTimer_ / tableCrossfadeDuration_, 0.0f, 1.0f)
				: 1.0f;
			const float prevAlpha = baseViewInfo.Alpha * (1.0f - fade);
			const float currAlpha = baseViewInfo.Alpha * fade;

			if (prevAlpha > 0.0f) {
				const int compositeWidth = std::max(1, static_cast<int>(std::ceil(componentWidth)));
				const int compositeHeight = std::max(1, static_cast<int>(std::ceil(componentHeight)));
				ViewInfo prevView = baseViewInfo;
				prevView.ImageWidth = static_cast<float>(compositeWidth);
				prevView.ImageHeight = static_cast<float>(compositeHeight);

				if (wholePageTransition_) {
					SDL_FRect dst{ originX, originY, componentWidth, componentHeight };
					SDL::renderCopyF(previousTableTexture_, prevAlpha, nullptr, &dst, prevView, layoutW, layoutH);
				} else {
					for (const auto& previousPanel : previousPanelStates_) {
						if (transitioningTableIndices_.find(previousPanel.tableIndex) == transitioningTableIndices_.end()) {
							continue;
						}
						const int srcX = std::max(0, static_cast<int>(std::floor(previousPanel.x)));
						const int srcW = std::max(1, std::min(compositeWidth - srcX,
							static_cast<int>(std::ceil(previousPanel.width))));
						if (srcX >= compositeWidth || srcW <= 0) continue;
						SDL_Rect src{ srcX, 0, srcW, compositeHeight };
						SDL_FRect dst{ originX + previousPanel.x, originY, static_cast<float>(srcW), componentHeight };
						SDL::renderCopyF(previousTableTexture_, prevAlpha, &src, &dst, prevView, layoutW, layoutH);
					}
				}
			}

			if (wholePageTransition_) {
				if (currAlpha > 0.0f) {
					ViewInfo currView = baseViewInfo;
					currView.Alpha = currAlpha;
					currView.ImageWidth = 0.0f;
					currView.ImageHeight = 0.0f;
					drawPanelsBatched_(renderer, font, originX, originY, componentHeight,
						fade, currView, layoutW, layoutH, false, true);
				}
			} else {
				ViewInfo staticView = baseViewInfo;
				staticView.ImageWidth = 0.0f;
				staticView.ImageHeight = 0.0f;
				drawPanelsBatched_(renderer, font, originX, originY, componentHeight,
					1.0f, staticView, layoutW, layoutH, true, false);
				if (currAlpha > 0.0f) {
					ViewInfo transView = baseViewInfo;
					transView.Alpha = currAlpha;
					transView.ImageWidth = 0.0f;
					transView.ImageHeight = 0.0f;
					drawPanelsBatched_(renderer, font, originX, originY, componentHeight,
						fade, transView, layoutW, layoutH, true, true);
				}
			}
			return;
		}

		const uint64_t atlasGen = computePanelsAtlasGen_(font);
		const bool geomHit = pageGeomCache_ && pageGeomCache_->valid &&
			pageGeomCache_->scrollPos == currentPosition_ &&
			pageGeomCache_->originX == originX &&
			pageGeomCache_->originY == originY &&
			pageGeomCache_->componentHeight == componentHeight &&
			pageGeomCache_->layoutW == layoutW &&
			pageGeomCache_->layoutH == layoutH &&
			pageGeomCache_->monitor == monitor &&
			pageGeomCache_->rot == rot &&
			pageGeomCache_->mirror == mirror &&
			pageGeomCache_->containerX == baseViewInfo.ContainerX &&
			pageGeomCache_->containerY == baseViewInfo.ContainerY &&
			pageGeomCache_->containerW == baseViewInfo.ContainerWidth &&
			pageGeomCache_->containerH == baseViewInfo.ContainerHeight &&
			pageGeomCache_->textColorRgba == textColorRgba &&
			pageGeomCache_->letterSpacing == baseViewInfo.LetterSpacing &&
			pageGeomCache_->font == font &&
			pageGeomCache_->fontGen == fontGen &&
			pageGeomCache_->atlasGen == atlasGen;

		if (!geomHit) {
			ViewInfo directView = baseViewInfo;
			directView.Alpha = 1.0f;
			directView.ImageWidth = 0.0f;
			directView.ImageHeight = 0.0f;

			auto fresh = std::make_shared<CachedPageGeom>();
			uint64_t builtAtlasGen = atlasGen;
			for (int attempt = 0; attempt < 2; ++attempt) {
				fresh->outline.clear();
				fresh->fill.clear();
				GeometryBatch outlineBatch(&fresh->outline);
				GeometryBatch fillBatch(&fresh->fill);
				if (!appendPanelsBatched_(outlineBatch, fillBatch, font,
					originX, originY, componentHeight, directView, layoutW, layoutH,
					false, true)) {
					return;
				}
				outlineBatch.flush();
				fillBatch.flush();
				const uint64_t afterGen = computePanelsAtlasGen_(font);
				if (afterGen == builtAtlasGen || attempt == 1) {
					builtAtlasGen = afterGen;
					break;
				}
				builtAtlasGen = afterGen;
			}
			fresh->contentVersion = pageContentVersion_;
			fresh->scrollPos = currentPosition_;
			fresh->originX = originX;
			fresh->originY = originY;
			fresh->componentHeight = componentHeight;
			fresh->layoutW = layoutW;
			fresh->layoutH = layoutH;
			fresh->monitor = monitor;
			fresh->rot = rot;
			fresh->mirror = mirror;
			fresh->containerX = baseViewInfo.ContainerX;
			fresh->containerY = baseViewInfo.ContainerY;
			fresh->containerW = baseViewInfo.ContainerWidth;
			fresh->containerH = baseViewInfo.ContainerHeight;
			fresh->textColorRgba = textColorRgba;
			fresh->letterSpacing = baseViewInfo.LetterSpacing;
			fresh->font = font;
			fresh->fontGen = fontGen;
			fresh->atlasGen = builtAtlasGen;
			fresh->valid = true;
			pageGeomCache_ = std::move(fresh);

			if (currentPosition_ == 0.0f && !currentLayoutCacheKey_.empty()) {
				auto it = layoutCacheIndex_.find(currentLayoutCacheKey_);
				if (it != layoutCacheIndex_.end()) {
					if (it->second->pageGeoms.size() < pagePlan_.size()) {
						it->second->pageGeoms.resize(pagePlan_.size());
					}
					if (currentPageIndex_ < it->second->pageGeoms.size()) {
						it->second->pageGeoms[currentPageIndex_] = pageGeomCache_;
					}
				}
			}
		}

		pageGeomCache_->outline.draw(baseViewInfo.Alpha);
		pageGeomCache_->fill.draw(baseViewInfo.Alpha);
		return;
	}

	// Fallback offscreen target path when component uses rotation or reflection
	const int compositeWidth = std::max(1, static_cast<int>(std::ceil(componentWidth)));
	const int compositeHeight = std::max(1, static_cast<int>(std::ceil(componentHeight)));

	if (!ensureCompositeTexture_(renderer, compositeWidth, compositeHeight)) {
		return;
	}

	const Uint8 noDataAlpha = static_cast<Uint8>(std::lround(noDataOpacity * 255.0f));
	if (!compositeValid_ || tableCrossfading_ || compositeScroll_ != currentPosition_ ||
		compositeNoDataAlpha_ != noDataAlpha) {
		compositeValid_ = false;
		if (!composePage_(renderer, componentWidth, componentHeight, noDataAlpha)) return;
		compositeScroll_ = currentPosition_;
		compositeNoDataAlpha_ = noDataAlpha;
		compositeValid_ = !tableCrossfading_;
	}

	SDL_FRect destination{
		baseViewInfo.XRelativeToOrigin(),
		baseViewInfo.YRelativeToOrigin(),
		componentWidth,
		componentHeight
	};

	ViewInfo foregroundView = baseViewInfo;
	foregroundView.ImageWidth = static_cast<float>(compositeWidth);
	foregroundView.ImageHeight = static_cast<float>(compositeHeight);

	SDL::renderCopyF(
		compositeTexture_,
		baseViewInfo.Alpha,
		nullptr,
		&destination,
		foregroundView,
		layoutW,
		layoutH
	);
}

bool ReloadableHiscores::composePage_(SDL_Renderer* renderer, float componentWidth,
	float componentHeight, Uint8 noDataAlpha) {
	FontManager* font = baseViewInfo.font ? baseViewInfo.font : fontInst_;
	if (!font) return false;
	SDL_Texture* previousTarget = SDL_GetRenderTarget(renderer);

	if (!SDL_SetRenderTarget(renderer, compositeTexture_)) {
		LOG_ERROR(
			"ReloadableHiscores",
			"Failed to select foreground composite target: " +
			std::string(SDL_GetError())
		);
		return false;
	}

	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);

	if (pagePanels_.empty()) {
		const float targetPixelHeight = noDataScale_ * font->getMaxHeight();
		const auto* mip = font->getMipLevelForHeight(targetPixelHeight);
		if (mip && mip->height > 0) {
			if (auto* engine = font->getTextEngineAtlas(mip)) {
				const float k = targetPixelHeight / mip->height;
				const SDL_Color c = applyAlphaScale(baseViewInfo.textColor, static_cast<float>(noDataAlpha) / 255.0f);
				GeometryBatch outlineBatch, fillBatch;
				float y = noDataStartY_;
				for (size_t i = 0; i < kNoDataLines.size(); ++i) {
					const float x = std::max(0.0f, (noDataViewWidth_ - noDataLineWidths_[i]) * 0.5f);
					engine->append(outlineBatch, fillBatch, kNoDataLines[i], x, std::round(y),
						k, c, k < 1.f, baseViewInfo.LetterSpacing);
					y += noDataLineStep_;
				}
				outlineBatch.flush();
				fillBatch.flush();
			}
		}
	}
	else {
		const float fade =
			tableCrossfading_ &&
			tableCrossfadeDuration_ > 0.0f
			? std::clamp(tableCrossfadeTimer_ / tableCrossfadeDuration_, 0.0f, 1.0f)
			: 1.0f;

		const Uint8 previousAlpha = static_cast<Uint8>(std::lround((1.0f - fade) * 255.0f));
		const Uint8 currentAlpha = static_cast<Uint8>(std::lround(fade * 255.0f));

		if (tableCrossfading_ && previousTableTexture_) {
			SDL_SetTextureAlphaMod(previousTableTexture_, previousAlpha);

			if (wholePageTransition_) {
				const SDL_FRect previousDestination{ 0.0f, 0.0f, componentWidth, componentHeight };
				SDL_RenderTexture(renderer, previousTableTexture_, nullptr, &previousDestination);
			}
			else {
				for (const auto& previousPanel : previousPanelStates_) {
					if (transitioningTableIndices_.find(previousPanel.tableIndex) == transitioningTableIndices_.end()) {
						continue;
					}
					const int sourceX = std::max(0, static_cast<int>(std::floor(previousPanel.x)));
					const int sourceWidth = std::max(1, std::min(
						compositeTextureWidth_ - sourceX,
						static_cast<int>(std::ceil(previousPanel.width))));
					if (sourceX >= compositeTextureWidth_ || sourceWidth <= 0) continue;
					const SDL_Rect source{sourceX, 0, sourceWidth, compositeTextureHeight_};
					const SDL_FRect destination{
						previousPanel.x, 0.0f, static_cast<float>(sourceWidth), componentHeight
					};
					SDL_FRect sourceF; SDL_RectToFRect(&source, &sourceF);
					SDL_RenderTexture(renderer, previousTableTexture_, &sourceF, &destination);
				}
			}
		}

		if (!tableCrossfading_ || wholePageTransition_) {
			drawPanelsToTarget_(renderer, font, componentWidth, componentHeight, currentAlpha, false, true);
		}
		else {
			drawPanelsToTarget_(renderer, font, componentWidth, componentHeight, 255, true, false);
			drawPanelsToTarget_(renderer, font, componentWidth, componentHeight, currentAlpha, true, true);
		}
	}

	if (!SDL_SetRenderTarget(renderer, previousTarget)) {
		LOG_ERROR(
			"ReloadableHiscores",
			"Failed to restore page render target: " +
			std::string(SDL_GetError())
		);
		return false;
	}

	return true;
}

void ReloadableHiscores::draw() {
	drawPages_();
}

bool ReloadableHiscores::appendRenderState(uint64_t& hash) const {
	if (quantizeAlpha8(baseViewInfo.Alpha) == 0 && quantizeAlpha8(baseViewInfo.BackgroundAlpha) == 0) {
		hashMixU64(hash, 0x4c4849535f484944ULL); // hidden ReloadableHiscores
		hashMixU64(hash, static_cast<uint64_t>(baseViewInfo.Layer));
		return true;
	}
	if (needsRedraw_ || tableCrossfading_) {
		return false;
	}

	uint8_t noDataAlpha8 = 255;
	if (pagePanels_.empty()) {
		if (!showingNoData_) {
			noDataAlpha8 = 0;
		}
		else if (noDataElapsed_ > kNoDataHoldSeconds) {
			const float noDataOpacity = 1.0f - std::clamp(
				(noDataElapsed_ - kNoDataHoldSeconds) / kNoDataFadeSeconds,
				0.0f, 1.0f);
			noDataAlpha8 = quantizeAlpha8(noDataOpacity);
		}
	}

	hashMixU64(hash, 4ULL);
	hashCommonViewInfo(hash, baseViewInfo);
	hashMixU64(hash, reinterpret_cast<uintptr_t>(highScoreTablePtr_.get()));
	hashMixU64(hash, pageContentVersion_);
	hashMixU64(hash, static_cast<uint64_t>(currentPageIndex_));
	hashMixU64(hash, static_cast<uint64_t>(currentTableIndex_));
	hashMixU64(hash, static_cast<uint64_t>(pagePanels_.size()));
	hashMixU64(hash, showingNoData_ ? 1ULL : 0ULL);
	hashMixU64(hash, static_cast<uint64_t>(noDataAlpha8));
	hashMixU64(hash, static_cast<uint64_t>(std::lround(currentPosition_ * 4.0f)));
	hashMixU64(hash, lastRenderedRevision_);
	hashMixU64(hash, lastSeenGlobalRevision_);
	return true;
}
