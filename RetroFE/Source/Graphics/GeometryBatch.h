#pragma once

#include <SDL3/SDL.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>

// Cached draw runs (vertices + rebased indices + unscaled base alphas) built
// at Alpha=1.0f so steady and fading frames can issue SDL_RenderGeometry calls
// without re-shaping text or re-transforming glyphs every frame.
struct RetainedGeometry {
    struct Run {
        SDL_Renderer* renderer = nullptr;
        SDL_Texture* texture = nullptr;
        std::vector<SDL_Vertex> vertices;
        std::vector<float> baseAlphas;
        std::vector<int> indices;
    };

    std::vector<Run> runs;
    float lastAppliedAlpha = 1.0f;

    void clear() {
        runs.clear();
        lastAppliedAlpha = 1.0f;
    }

    bool empty() const {
        return runs.empty();
    }

    void append(SDL_Renderer* renderer, SDL_Texture* texture,
        const SDL_Vertex* vertices, int vertexCount,
        const int* indices, int indexCount) {
        if (!vertexCount || !indexCount) return;
        if (runs.empty() || runs.back().renderer != renderer || runs.back().texture != texture) {
            runs.push_back(Run{ renderer, texture, {}, {}, {} });
        }
        Run& run = runs.back();
        const int baseVertex = static_cast<int>(run.vertices.size());
        run.vertices.insert(run.vertices.end(), vertices, vertices + vertexCount);
        run.baseAlphas.reserve(run.baseAlphas.size() + static_cast<size_t>(vertexCount));
        for (int i = 0; i < vertexCount; ++i) {
            run.baseAlphas.push_back(vertices[i].color.a);
        }
        run.indices.reserve(run.indices.size() + static_cast<size_t>(indexCount));
        for (int i = 0; i < indexCount; ++i) {
            run.indices.push_back(indices[i] + baseVertex);
        }
        lastAppliedAlpha = 1.0f;
    }

    bool draw(float alpha = 1.0f) {
        const float clamped = std::clamp(alpha, 0.0f, 1.0f);
        if (clamped <= 0.0f || runs.empty()) return true;
        if (std::abs(clamped - lastAppliedAlpha) > 1e-5f) {
            for (auto& run : runs) {
                const size_t n = run.vertices.size();
                for (size_t i = 0; i < n; ++i) {
                    run.vertices[i].color.a = run.baseAlphas[i] * clamped;
                }
            }
            lastAppliedAlpha = clamped;
        }
        for (const auto& run : runs) {
            if (!run.indices.empty()) {
                if (!SDL_RenderGeometry(run.renderer, run.texture,
                    run.vertices.data(), static_cast<int>(run.vertices.size()),
                    run.indices.data(), static_cast<int>(run.indices.size()))) {
                    return false;
                }
            }
        }
        return true;
    }
};

// A bounded, allocation-free sequence of adjacent geometry runs. Flush before
// changing render target, viewport, clip, texture blend/filter state, or atlas
// contents. Tint and alpha must already be captured in the supplied vertices.
// The caller owns all resources and explicitly flushes before they go away.
class GeometryBatch {
public:
    GeometryBatch() = default;
    explicit GeometryBatch(RetainedGeometry* capture) : capture_(capture) {}
    GeometryBatch(const GeometryBatch&) = delete;
    GeometryBatch& operator=(const GeometryBatch&) = delete;

    // Offscreen atlas draws already have destination coordinates. Preserve the
    // texture modulation that SDL_RenderTexture would otherwise apply for them.
    bool appendTexture(SDL_Renderer* renderer, SDL_Texture* texture,
        const SDL_Rect& src, const SDL_FRect& dst) {
        if (!texture || texture->w <= 0 || texture->h <= 0) return false;
        if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return true;
        SDL_FColor color{1, 1, 1, 1};
        if (!SDL_GetTextureColorModFloat(texture, &color.r, &color.g, &color.b) ||
            !SDL_GetTextureAlphaModFloat(texture, &color.a)) return false;
        const float u0 = float(src.x) / texture->w;
        const float v0 = float(src.y) / texture->h;
        const float u1 = float(src.x + src.w) / texture->w;
        const float v1 = float(src.y + src.h) / texture->h;
        const SDL_Vertex vertices[] = {
            {{dst.x, dst.y}, color, {u0, v0}},
            {{dst.x + dst.w, dst.y}, color, {u1, v0}},
            {{dst.x + dst.w, dst.y + dst.h}, color, {u1, v1}},
            {{dst.x, dst.y + dst.h}, color, {u0, v1}}
        };
        constexpr int indices[] = {0, 1, 2, 0, 2, 3};
        return append(renderer, texture, vertices, 4, indices, 6);
    }

    // Colors belong to this glyph quad. A clipped glyph can pass colors
    // interpolated at its clipped top and bottom edges.
    bool appendGradientTexture(SDL_Renderer* renderer, SDL_Texture* texture,
        const SDL_Rect& src, const SDL_FRect& dst,
        SDL_FColor top, SDL_FColor bottom) {
        if (!texture || texture->w <= 0 || texture->h <= 0) return false;
        if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return true;
        const float u0 = float(src.x) / texture->w;
        const float v0 = float(src.y) / texture->h;
        const float u1 = float(src.x + src.w) / texture->w;
        const float v1 = float(src.y + src.h) / texture->h;
        const SDL_Vertex vertices[] = {
            {{dst.x, dst.y}, top, {u0, v0}},
            {{dst.x + dst.w, dst.y}, top, {u1, v0}},
            {{dst.x + dst.w, dst.y + dst.h}, bottom, {u1, v1}},
            {{dst.x, dst.y + dst.h}, bottom, {u0, v1}}
        };
        constexpr int indices[] = {0, 1, 2, 0, 2, 3};
        return append(renderer, texture, vertices, 4, indices, 6);
    }

    bool append(SDL_Renderer* renderer, SDL_Texture* texture,
        const SDL_Vertex* vertices, int vertexCount,
        const int* indices, int indexCount) {
        if (!renderer || vertexCount < 0 || indexCount < 0 ||
            vertexCount > static_cast<int>(vertices_.size()) ||
            indexCount > static_cast<int>(indices_.size()) ||
            (vertexCount && !vertices) || (indexCount && !indices)) {
            return SDL_SetError("Invalid geometry batch input");
        }
        if (!vertexCount || !indexCount) return true;
        if (capture_) {
            capture_->append(renderer, texture, vertices, vertexCount, indices, indexCount);
            return true;
        }
        if (renderer_ != renderer || texture_ != texture ||
            vertexCount_ + vertexCount > static_cast<int>(vertices_.size()) ||
            indexCount_ + indexCount > static_cast<int>(indices_.size())) {
            if (!flush()) return false;
        }
        renderer_ = renderer;
        texture_ = texture;
        std::copy_n(vertices, vertexCount, vertices_.data() + vertexCount_);
        for (int i = 0; i < indexCount; ++i) {
            indices_[indexCount_ + i] = indices[i] + vertexCount_;
        }
        vertexCount_ += vertexCount;
        indexCount_ += indexCount;
        return true;
    }

    bool flush() {
        if (capture_) return true;
        bool result = true;
        if (indexCount_) {
            result = SDL_RenderGeometry(renderer_, texture_, vertices_.data(),
                vertexCount_, indices_.data(), indexCount_);
        }
        vertexCount_ = indexCount_ = 0;
        renderer_ = nullptr;
        texture_ = nullptr;
        return result;
    }

private:
    std::array<SDL_Vertex, 256 * 4> vertices_;
    std::array<int, 256 * 6> indices_;
    RetainedGeometry* capture_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int vertexCount_ = 0;
    int indexCount_ = 0;
};
