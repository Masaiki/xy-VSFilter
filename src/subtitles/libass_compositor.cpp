/*
 *  Copyright (C) 2003-2006 Gabest
 *  http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "stdafx.h"
#include "libass_compositor.h"
#include "subtitle_blend.h"
#include <algorithm>
#include <cstdint>
#include <numeric>
#include <queue>

namespace
{
    struct LibassTile
    {
        const ASS_Image *image;
        RECT allocation_rect;
    };

    struct LibassComponent
    {
        RECT allocation_rect;
        std::vector<int> tile_indices;
    };

    RECT NormalizeLibassAllocationRect(RECT rect, XyColorSpace color_space)
    {
        // YUV bitmap layouts require an even origin; every layout requires even dimensions.
        switch (color_space) {
        case XY_CS_AYUV_PLANAR:
        case XY_CS_AYUV:
        case XY_CS_AUYV:
            if (rect.left & 1) --rect.left;
            if (rect.top & 1) --rect.top;
            break;
        default:
            break;
        }
        rect.right += (rect.right - rect.left) & 1;
        rect.bottom += (rect.bottom - rect.top) & 1;
        return rect;
    }

    RECT GetLibassAllocationRect(const ASS_Image &image, XyColorSpace color_space)
    {
        const RECT rect = { image.dst_x, image.dst_y,
                            image.dst_x + image.w, image.dst_y + image.h };
        return NormalizeLibassAllocationRect(rect, color_space);
    }

    bool IsVisibleTile(const ASS_Image& tile)
    {
        return tile.w > 0 && tile.h > 0 && (tile.color & 0xff) != 0xff;
    }

    std::vector<LibassTile> CollectLibassTiles(const ASS_Image *images, XyColorSpace color_space)
    {
        std::vector<LibassTile> tiles;
        for (auto image = images; image != nullptr; image = image->next) {
            if (IsVisibleTile(*image)) tiles.push_back({ image, GetLibassAllocationRect(*image, color_space) });
        }
        return tiles;
    }

    bool RectanglesOverlap(const RECT &first, const RECT &second)
    {
        return first.left < second.right && second.left < first.right &&
               first.top < second.bottom && second.top < first.bottom;
    }

    RECT BoundingRect(const RECT &first, const RECT &second)
    {
        return RECT{ min(first.left, second.left), min(first.top, second.top),
                     max(first.right, second.right), max(first.bottom, second.bottom) };
    }

    __int64 RectArea(const RECT &rect)
    {
        return static_cast<__int64>(rect.right - rect.left) * (rect.bottom - rect.top);
    }

    class TileDsu
    {
        std::vector<int> parent;
        std::vector<unsigned char> rank;

    public:
        explicit TileDsu(int count) : parent(count), rank(count, 0)
        {
            std::iota(parent.begin(), parent.end(), 0);
        }

        int Find(int x)
        {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];
                x = parent[x];
            }
            return x;
        }

        void Unite(int a, int b)
        {
            a = Find(a);
            b = Find(b);
            if (a == b)
                return;
            if (rank[a] < rank[b])
                std::swap(a, b);
            parent[b] = a;
            if (rank[a] == rank[b])
                ++rank[a];
        }
    };

    struct OverlapSegNode
    {
        LONG cover_max_r;
        int cover_rep;
        LONG sub_max_r;
        int sub_rep;
        bool sub_unified;
    };

    class OverlapSegTree
    {
        std::vector<OverlapSegNode> nodes;
        TileDsu &dsu;

    public:
        OverlapSegTree(int m, TileDsu &d)
            : nodes(static_cast<size_t>(m) * 4, { 0, -1, 0, -1, true }), dsu(d) {}

        void UniteSubtree(int u, int nl, int nr, LONG r_left, int tile_idx)
        {
            OverlapSegNode &node = nodes[u];
            if (node.sub_rep < 0 || node.sub_max_r <= r_left)
                return;
            if (node.cover_rep >= 0 && node.cover_max_r > r_left)
                dsu.Unite(tile_idx, node.cover_rep);
            if (node.sub_unified) {
                dsu.Unite(tile_idx, node.sub_rep);
                return;
            }
            if (nr - nl > 1) {
                const int mid = nl + (nr - nl) / 2;
                UniteSubtree(u * 2, nl, mid, r_left, tile_idx);
                UniteSubtree(u * 2 + 1, mid, nr, r_left, tile_idx);
            }
            node.sub_unified = true;
        }

        void Visit(int u, int nl, int nr, int ql, int qr, LONG r_left, LONG r_right, int tile_idx)
        {
            OverlapSegNode &node = nodes[u];
            if (node.cover_rep >= 0 && node.cover_max_r > r_left)
                dsu.Unite(tile_idx, node.cover_rep);

            if (ql <= nl && nr <= qr) {
                if (node.sub_rep >= 0 && node.sub_max_r > r_left) {
                    if (node.sub_unified)
                        dsu.Unite(tile_idx, node.sub_rep);
                    else
                        UniteSubtree(u, nl, nr, r_left, tile_idx);
                }
                if (node.cover_rep < 0 || r_right > node.cover_max_r) {
                    node.cover_max_r = r_right;
                    node.cover_rep = tile_idx;
                }
                if (node.sub_rep < 0 || r_right > node.sub_max_r) {
                    node.sub_max_r = r_right;
                    node.sub_rep = tile_idx;
                }
                node.sub_unified = true;
                return;
            }

            const int mid = nl + (nr - nl) / 2;
            if (ql < mid)
                Visit(u * 2, nl, mid, ql, qr, r_left, r_right, tile_idx);
            if (qr > mid)
                Visit(u * 2 + 1, mid, nr, ql, qr, r_left, r_right, tile_idx);

            LONG best_r = node.cover_max_r;
            int best_rep = node.cover_rep;
            const OverlapSegNode &left_child = nodes[u * 2];
            if (left_child.sub_rep >= 0 && (best_rep < 0 || left_child.sub_max_r > best_r)) {
                best_r = left_child.sub_max_r;
                best_rep = left_child.sub_rep;
            }
            const OverlapSegNode &right_child = nodes[u * 2 + 1];
            if (right_child.sub_rep >= 0 && (best_rep < 0 || right_child.sub_max_r > best_r)) {
                best_r = right_child.sub_max_r;
                best_rep = right_child.sub_rep;
            }
            node.sub_max_r = best_r;
            node.sub_rep = best_rep;
            node.sub_unified = false;
        }
    };

    std::vector<LibassComponent> FindOverlapComponentsSegTree(const std::vector<LibassTile> &tiles)
    {
        TileDsu dsu(static_cast<int>(tiles.size()));
        std::vector<LONG> ys;
        ys.reserve(tiles.size() * 2);
        std::vector<int> order;
        order.reserve(tiles.size());
        for (size_t i = 0; i < tiles.size(); ++i) {
            const RECT &r = tiles[i].allocation_rect;
            if (r.left >= r.right || r.top >= r.bottom)
                continue;
            ys.push_back(r.top);
            ys.push_back(r.bottom);
            order.push_back(static_cast<int>(i));
        }
        if (order.size() >= 2) {
            std::sort(ys.begin(), ys.end());
            ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
            const int m = static_cast<int>(ys.size()) - 1;
            std::sort(order.begin(), order.end(), [&tiles](int a, int b) {
                return tiles[a].allocation_rect.left < tiles[b].allocation_rect.left;
            });
            OverlapSegTree tree(m, dsu);
            for (int tile_index : order) {
                const RECT &r = tiles[tile_index].allocation_rect;
                const int ql = static_cast<int>(std::lower_bound(ys.begin(), ys.end(), r.top) - ys.begin());
                const int qr = static_cast<int>(std::lower_bound(ys.begin(), ys.end(), r.bottom) - ys.begin());
                tree.Visit(1, 0, m, ql, qr, r.left, r.right, tile_index);
            }
        }

        std::vector<int> root_to_component(tiles.size(), -1);
        std::vector<LibassComponent> components;
        components.reserve(tiles.size());
        // Emit components ordered by first libass tile while preserving tile draw order inside each.
        for (size_t i = 0; i < tiles.size(); ++i) {
            const int root = dsu.Find(static_cast<int>(i));
            int comp_index = root_to_component[root];
            if (comp_index < 0) {
                comp_index = static_cast<int>(components.size());
                root_to_component[root] = comp_index;
                components.push_back({ tiles[i].allocation_rect, std::vector<int>(1, static_cast<int>(i)) });
            } else {
                LibassComponent &component = components[comp_index];
                component.allocation_rect = BoundingRect(component.allocation_rect, tiles[i].allocation_rect);
                component.tile_indices.push_back(static_cast<int>(i));
            }
        }
        return components;
    }

    std::vector<LibassComponent> FindOverlapComponents(const std::vector<LibassTile> &tiles)
    {
        // The incremental search is fastest when a frame has few components, but it compares
        // each tile with every component so far. Give it the segment tree's O(N log N) order of
        // work, and regroup the frame with the segment tree if it needs more.
        size_t log2_tiles = 1;
        while ((size_t(1) << log2_tiles) < tiles.size())
            ++log2_tiles;
        const size_t work_budget = 8 * tiles.size() * log2_tiles + 64;
        size_t work = 0;

        std::vector<LibassComponent> components;
        components.reserve(tiles.size());
        std::vector<size_t> matching_components;
        matching_components.reserve(tiles.size());

        for (size_t tile_index = 0; tile_index < tiles.size(); ++tile_index) {
            const RECT &tile_rect = tiles[tile_index].allocation_rect;
            matching_components.clear();

            work += components.size();
            if (work > work_budget)
                return FindOverlapComponentsSegTree(tiles);
            for (size_t component_index = 0;
                 component_index < components.size();
                 ++component_index) {
                const LibassComponent &component = components[component_index];
                // A component bounding box is only a broad-phase rejection test. Bounding boxes
                // can overlap through empty space, so an actual member must confirm connectivity.
                if (!RectanglesOverlap(component.allocation_rect, tile_rect))
                    continue;

                bool overlaps_member = false;
                // Nearby libass tiles tend to be close in draw order, so search recent members first.
                for (auto member = component.tile_indices.rbegin();
                     member != component.tile_indices.rend();
                     ++member) {
                    ++work;
                    if (RectanglesOverlap(tiles[*member].allocation_rect, tile_rect)) {
                        overlaps_member = true;
                        break;
                    }
                }
                if (work > work_budget)
                    return FindOverlapComponentsSegTree(tiles);

                if (overlaps_member)
                    matching_components.push_back(component_index);
            }

            if (matching_components.empty()) {
                components.push_back({ tile_rect, std::vector<int>(1, static_cast<int>(tile_index)) });
                continue;
            }

            const size_t destination_index = matching_components.front();
            if (matching_components.size() == 1) {
                LibassComponent &destination = components[destination_index];
                destination.allocation_rect = BoundingRect(destination.allocation_rect, tile_rect);
                destination.tile_indices.push_back(static_cast<int>(tile_index));
                continue;
            }

            RECT merged_rect = BoundingRect(components[destination_index].allocation_rect, tile_rect);
            std::vector<int> merged_indices =
                std::move(components[destination_index].tile_indices);
            for (size_t match_index = 1;  match_index < matching_components.size(); ++match_index) {
                LibassComponent &source = components[matching_components[match_index]];
                merged_rect = BoundingRect(merged_rect, source.allocation_rect);
                work += merged_indices.size() + source.tile_indices.size();

                std::vector<int> combined_indices;
                combined_indices.reserve(merged_indices.size() + source.tile_indices.size());
                std::merge(merged_indices.begin(), merged_indices.end(),
                           source.tile_indices.begin(), source.tile_indices.end(),
                           std::back_inserter(combined_indices));
                merged_indices.swap(combined_indices);
            }
            // The current tile is newer than every existing component member.
            merged_indices.push_back(static_cast<int>(tile_index));
            components[destination_index] = { merged_rect, std::move(merged_indices) };

            // The destination is the first (lowest) match, so removing later matches in reverse
            // keeps its index stable and retains component order by first libass tile.
            work += components.size() - matching_components[1];
            for (size_t match_index = matching_components.size(); match_index > 1; --match_index) {
                components.erase(components.begin() + matching_components[match_index - 1]);
            }
            if (work > work_budget)
                return FindOverlapComponentsSegTree(tiles);
        }

        return components;
    }

    struct SpatialCluster
    {
        size_t begin;
        size_t end;
        RECT bounds;
        __int64 area;
    };

    struct SpatialClusterLess
    {
        bool operator()(const SpatialCluster &a, const SpatialCluster &b) const
        {
            if (a.area != b.area)
                return a.area < b.area;
            const size_t count_a = a.end - a.begin;
            const size_t count_b = b.end - b.begin;
            if (count_a != count_b)
                return count_a < count_b;
            return a.begin < b.begin;
        }
    };

    struct ComponentMergeCandidate
    {
        __int64 area_increase;
        size_t first;
        size_t second;
    };

    struct ComponentMergeCandidateGreater
    {
        bool operator()(const ComponentMergeCandidate &first, const ComponentMergeCandidate &second) const
        {
            if (first.area_increase != second.area_increase)
                return first.area_increase > second.area_increase;
            if (first.first != second.first)
                return first.first > second.first;
            return first.second > second.second;
        }
    };

    ComponentMergeCandidate GetMergeCandidate(
        const std::vector<LibassComponent> &components, size_t first, size_t second)
    {
        const RECT merged_rect = BoundingRect(components[first].allocation_rect,
                                              components[second].allocation_rect);
        return ComponentMergeCandidate{
            RectArea(merged_rect) - RectArea(components[first].allocation_rect)
                                  - RectArea(components[second].allocation_rect),
            first,
            second
        };
    }

    void MergeComponentsToLimit(std::vector<LibassComponent> &components, size_t limit)
    {
        if (components.size() <= limit)
            return;

        // Avoid O(C^2) pairwise heap construction when frames contain hundreds or thousands of tiles.
        const size_t kExactMergeThreshold = 64;
        if (components.size() > kExactMergeThreshold) {
            const size_t target = (std::max)(limit, kExactMergeThreshold);
            std::vector<size_t> indices(components.size());
            std::iota(indices.begin(), indices.end(), 0);

            auto make_cluster = [&](size_t begin, size_t end) {
                RECT bounds = components[indices[begin]].allocation_rect;
                for (size_t i = begin + 1; i < end; ++i)
                    bounds = BoundingRect(bounds, components[indices[i]].allocation_rect);
                return SpatialCluster{ begin, end, bounds, RectArea(bounds) };
            };

            std::priority_queue<SpatialCluster,
                                std::vector<SpatialCluster>,
                                SpatialClusterLess> splittable;
            std::vector<SpatialCluster> done_clusters;
            splittable.push(make_cluster(0, indices.size()));

            while (splittable.size() + done_clusters.size() < target && !splittable.empty()) {
                SpatialCluster c = splittable.top();
                splittable.pop();

                const bool split_x = (static_cast<__int64>(c.bounds.right) - c.bounds.left) >=
                                     (static_cast<__int64>(c.bounds.bottom) - c.bounds.top);
                const size_t mid = c.begin + (c.end - c.begin) / 2;
                std::nth_element(indices.begin() + c.begin, indices.begin() + mid, indices.begin() + c.end,
                    [&components, split_x](size_t a, size_t b) {
                        const RECT &ra = components[a].allocation_rect;
                        const RECT &rb = components[b].allocation_rect;
                        const __int64 ax = static_cast<__int64>(ra.left) + ra.right;
                        const __int64 bx = static_cast<__int64>(rb.left) + rb.right;
                        const __int64 ay = static_cast<__int64>(ra.top) + ra.bottom;
                        const __int64 by = static_cast<__int64>(rb.top) + rb.bottom;
                        const __int64 pa = split_x ? ax : ay;
                        const __int64 pb = split_x ? bx : by;
                        if (pa != pb)
                            return pa < pb;
                        const __int64 sa = split_x ? ay : ax;
                        const __int64 sb = split_x ? by : bx;
                        if (sa != sb)
                            return sa < sb;
                        return a < b;
                    });

                const SpatialCluster left = make_cluster(c.begin, mid);
                const SpatialCluster right = make_cluster(mid, c.end);
                if (left.end - left.begin > 1)
                    splittable.push(left);
                else
                    done_clusters.push_back(left);
                if (right.end - right.begin > 1)
                    splittable.push(right);
                else
                    done_clusters.push_back(right);
            }

            while (!splittable.empty()) {
                done_clusters.push_back(splittable.top());
                splittable.pop();
            }

            std::vector<LibassComponent> collapsed;
            collapsed.reserve(done_clusters.size());
            for (const SpatialCluster &c : done_clusters) {
                if (c.end - c.begin == 1) {
                    collapsed.push_back(std::move(components[indices[c.begin]]));
                } else {
                    size_t total_tiles = 0;
                    for (size_t i = c.begin; i < c.end; ++i)
                        total_tiles += components[indices[i]].tile_indices.size();
                    std::vector<int> merged_indices;
                    merged_indices.reserve(total_tiles);
                    for (size_t i = c.begin; i < c.end; ++i) {
                        const auto &src = components[indices[i]].tile_indices;
                        merged_indices.insert(merged_indices.end(), src.begin(), src.end());
                    }
                    std::sort(merged_indices.begin(), merged_indices.end());
                    collapsed.push_back({ c.bounds, std::move(merged_indices) });
                }
            }
            components.swap(collapsed);

            if (components.size() <= limit) {
                std::sort(components.begin(), components.end(),
                    [](const LibassComponent &first, const LibassComponent &second) {
                        return first.tile_indices.front() < second.tile_indices.front();
                    });
                return;
            }
        }

        components.reserve(components.size() * 2);
        std::vector<bool> active(components.size(), true);
        std::vector<ComponentMergeCandidate> candidate_storage;
        const size_t component_count = components.size();
        candidate_storage.reserve(component_count * (component_count - 1) / 2);
        // Build the initial heap from every possible pair in linear time. New pairs are added only
        // for each merged component, avoiding a full O(n^2) rescan after every merge.
        for (size_t i = 0; i + 1 < components.size(); ++i) {
            for (size_t j = i + 1; j < components.size(); ++j)
                candidate_storage.push_back(GetMergeCandidate(components, i, j));
        }
        std::priority_queue<ComponentMergeCandidate,
                            std::vector<ComponentMergeCandidate>,
                            ComponentMergeCandidateGreater> candidates(
                                ComponentMergeCandidateGreater(), std::move(candidate_storage));

        size_t active_count = components.size();
        while (active_count > limit) {
            ComponentMergeCandidate best;
            do {
                best = candidates.top();
                candidates.pop();
            } while (!active[best.first] || !active[best.second]);

            const RECT merged_rect = BoundingRect(components[best.first].allocation_rect,
                                                  components[best.second].allocation_rect);
            std::vector<int> merged_indices;
            merged_indices.reserve(components[best.first].tile_indices.size()
                                   + components[best.second].tile_indices.size());
            // Both inputs are in libass order, so a sorted merge retains exact draw order.
            std::merge(components[best.first].tile_indices.begin(), components[best.first].tile_indices.end(),
                       components[best.second].tile_indices.begin(), components[best.second].tile_indices.end(),
                       std::back_inserter(merged_indices));

            active[best.first] = false;
            active[best.second] = false;
            components.push_back({ merged_rect, std::move(merged_indices) });
            active.push_back(true);
            const size_t merged_index = components.size() - 1;

            // Components are immutable once added. Candidates referencing deactivated entries
            // can therefore remain in the heap and be discarded lazily when they reach the top.
            for (size_t i = 0; i < merged_index; ++i) {
                if (active[i])
                    candidates.push(GetMergeCandidate(components, i, merged_index));
            }
            --active_count;
        }

        std::vector<LibassComponent> merged_components;
        merged_components.reserve(active_count);
        for (size_t i = 0; i < components.size(); ++i) {
            if (active[i])
                merged_components.push_back(std::move(components[i]));
        }

        // Keep output IDs deterministic and preserve the same broad order as libass.
        std::sort(merged_components.begin(), merged_components.end(),
            [](const LibassComponent &first, const LibassComponent &second) {
                return first.tile_indices.front() < second.tile_indices.front();
            });
        components.swap(merged_components);
    }

    // Both output strategies draw exactly the same tiles in libass order.
    void CompositeTile(XyBitmap& bitmap, const ASS_Image& tile, const XySubRenderFrameConfig& cfg)
    {
        if (tile.w <= 0 || tile.h <= 0 || (tile.color & 0xFF) == 0xFF)
            return;
        const int xoff = tile.dst_x - bitmap.x;
        const int yoff = tile.dst_y - bitmap.y;
        const uint32_t argb = (tile.color << 24) ^ (tile.color >> 8) ^ 0xFF000000;
        const uint32_t color = cfg.TransColor(argb);
        const BYTE opacity = static_cast<BYTE>(color >> 24);
        if (!opacity) return;

        for (int y = 0; y < tile.h; ++y) {
            const BYTE* mask = tile.bitmap + y * tile.stride;
            const int row = (yoff + y) * bitmap.pitch;
            if (cfg.xy_color_space == XY_CS_AYUV_PLANAR) {
                const int pos = row + xoff;
                SubtitleBlend::PlanarRow(bitmap.plans[0] + pos, bitmap.plans[1] + pos,
                    bitmap.plans[2] + pos, bitmap.plans[3] + pos, mask, tile.w, color, opacity);
            } else {
                SubtitleBlend::PackedRow(bitmap.plans[0] + row + xoff * 4, mask, tile.w,
                    color, opacity, cfg.xy_color_space == XY_CS_ARGB_F);
            }
        }
    }
}

XyBitmap& LibassCompositor::Allocate(XySubRenderFrame& frame, size_t index,
                                    const RECT& rect)
{
    auto& slot = m_current[index];
    // Consumers may still own either of the two most recent sets of canvases.
    if (!slot || slot.use_count() != 1) slot.reset(DEBUG_NEW XyBitmap());
    slot->Reset(rect, frame.config.xy_color_space);
    frame.AddBitmap(slot);
    return *slot;
}

CComPtr<XySubRenderFrame> LibassCompositor::Composite(const ASS_Image* images,
    const XySubRenderFrameConfig& cfg, int max_bitmap_count)
{
    m_current.swap(m_previous);
    auto newFrame = [&](UINT count) {
        m_current.resize(count);
        return CComPtr<XySubRenderFrame>(DEBUG_NEW XySubRenderFrame(cfg, count));
    };
    if (!images) return newFrame(0);

    const auto space = cfg.xy_color_space;
    if (max_bitmap_count <= 1) {
        // Avoid building the overlap graph when a single canvas is required.
        CRect bounds(0, 0, 0, 0);
        for (auto tile = images; tile; tile = tile->next) {
            if (IsVisibleTile(*tile))
                bounds |= CRect(tile->dst_x, tile->dst_y, tile->dst_x + tile->w, tile->dst_y + tile->h);
        }
        if (bounds.IsRectEmpty()) return newFrame(0);

        auto frame = newFrame(1);
        auto& bitmap = Allocate(*frame, 0, NormalizeLibassAllocationRect(bounds, space));
        for (auto tile = images; tile; tile = tile->next) {
            if (IsVisibleTile(*tile)) CompositeTile(bitmap, *tile, cfg);
        }
        return frame;
    }

    const auto tiles = CollectLibassTiles(images, space);
    auto components = FindOverlapComponents(tiles);
    MergeComponentsToLimit(components, static_cast<size_t>(max_bitmap_count));

    auto frame = newFrame(static_cast<UINT>(components.size()));
    for (size_t i = 0; i < components.size(); ++i) {
        const auto& component = components[i];
        const RECT rect = NormalizeLibassAllocationRect(component.allocation_rect, space);
        auto& bitmap = Allocate(*frame, i, rect);
        for (int index : component.tile_indices)
            CompositeTile(bitmap, *tiles[index].image, cfg);
    }
    return frame;
}
