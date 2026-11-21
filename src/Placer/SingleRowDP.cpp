#include "SingleRowDP.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <iostream>

namespace {

bool isVerticalOrientation(const std::string& orient) {
    if (orient.empty()) return false;
    return orient == "E" || orient == "W" || orient == "FE" || orient == "FW";
}

int roundDownToSite(int pos, int siteWidth, int rowStart) {
    if (siteWidth <= 0) return pos;
    int offset = pos - rowStart;
    if (offset >= 0) {
        return rowStart + (offset / siteWidth) * siteWidth;
    } 
    return rowStart + ((offset - siteWidth + 1) / siteWidth) * siteWidth;
}
int roundUpToSite(int pos, int siteWidth, int rowStart) {
    if (siteWidth <= 0) return pos;
    int offset = pos - rowStart;
    if (offset >= 0) {
        return rowStart + ((offset + siteWidth - 1) / siteWidth) * siteWidth;
    } 
    return rowStart + (offset / siteWidth) * siteWidth;
}

} // namespace

SingleRowDP::SingleRowDP(PlacementDB& db)
    : db_(db) {
    row_by_y_.reserve(db_.rows.size());
    for (const Row& row : db_.rows) {
        row_by_y_[row.y0] = &row;
    }
}

void SingleRowDP::run() {
    db_.rowSegments = buildSegments();
    // for (auto& seg : db_.rowSegments) {
    //     placeSegment(seg);
    // }
    std::cout << "[BuiltRowSegment] Built " << db_.rowSegments.size() << " row segments." << std::endl;
}

std::vector<RowSegment> SingleRowDP::buildSegments() {
    std::unordered_map<const Row*, std::vector<Component*>> movableByRow;
    std::unordered_map<const Row*, std::vector<Component*>> fixedByRow;
    // 分類 cell 成 fixed / movable，並依 row 分組
    for (Component& comp : db_.components) {
        const Row* row = findRowForComponent(comp);
        // if (!comp.fixed) {
        //     movableByRow[row].push_back(&comp);
        // } else {
        //     // 對於 fixed cell，可能跨多個 row，要加入所有相關 row
        //     for (const Row& r : db_.rows) { // sorted rows by y0
        //         if (comp.y >= r.y0 || comp.y + db_.macros[comp.macroName].height_dbu < r.y0 + db_.sites[r.siteName].height_dbu) {
        //             fixedByRow[&r].push_back(&comp);
        //         }
        //         if (comp.y + db_.macros[comp.macroName].height_dbu < r.y0) {
        //             break;
        //         }
        //     }
        // }
        if (!row) continue;
        if (comp.fixed) fixedByRow[row].push_back(&comp);
        else movableByRow[row].push_back(&comp);
    }

    // 只掃一次全部 component，收集 fixed macro 的矩形
    fixedRects_.clear();
    for (const Component& comp : db_.components) {
        if (!comp.fixed || !comp.hasMacro) continue;
        int width = comp.width_dbu;
        int height = comp.height_dbu;
        if (isVerticalOrientation(comp.orient)) std::swap(width, height);
        fixedRects_.push_back(FixedRect{comp.x, comp.x + width, comp.y, comp.y + height});
    }
    std::sort(fixedRects_.begin(), fixedRects_.end(),
              [](const FixedRect& a, const FixedRect& b) { return a.y0 < b.y0; });

    std::vector<RowSegment> segments;
    segments.reserve(db_.rows.size());
    // 為每個 row 建立 segment
    for (const Row& row : db_.rows) {
        auto movIt = movableByRow.find(&row);
        if (movIt == movableByRow.end() || movIt->second.empty()) continue;

        // 找出該row的 fixed cells vector
        std::vector<Component*> fixedVec;
        auto fixIt = fixedByRow.find(&row);
        if (fixIt != fixedByRow.end()) fixedVec = fixIt->second;    // if有 fixed cell

        collectSegmentsForRow(row, fixedVec, movIt->second, segments);
    }
    return segments;
}
// 為指定 row 建立 segment，並指派 cell 到 segment 裡
void SingleRowDP::collectSegmentsForRow(const Row& row,
                                        const std::vector<Component*>& fixed,
                                        const std::vector<Component*>& movable,
                                        std::vector<RowSegment>& out) const {
    if (row.stepX <= 0 || row.numSites <= 0) return;
    const int rowLeft = row.x0;
    const int rowRight = row.x0 + row.numSites * row.stepX;
    if (rowLeft >= rowRight) return;

    std::vector<std::pair<int,int>> blocked;    // 已被 fixed cell 或 macro block 佔用的區間
    blocked.reserve(fixed.size() + fixedRects_.size());

    for (Component* comp : fixed) { // 用該row的 fixed cell 找出 blocked 區間
        const int width = componentWidthDBU(*comp);
        const int fx0 = comp->x;
        const int fx1 = fx0 + width;
        if (fx1 <= rowLeft || fx0 >= rowRight) continue;
        blocked.emplace_back(std::max(fx0, rowLeft), std::min(fx1, rowRight));
    }

    int rowHeight = row.stepY;
    if (rowHeight == 0) {
        auto siteIt = db_.sites.find(row.siteName);
        if (siteIt != db_.sites.end()) rowHeight = siteIt->second.height_dbu;
    }
    const int rowTop = row.y0 + rowHeight;

    for (const FixedRect& fr : fixedRects_) {  // 檢查 macro block（已依 y0 排序）
        if (fr.y0 >= rowTop) break;             // 之後的 y0 都更高，不可能和這條 row 重疊
        // 檢查 macro block 和 row 的重疊情況
        const int gx0 = fr.x0;
        const int gx1 = fr.x1;
        const int gy0 = fr.y0;
        const int gy1 = fr.y1;
        const int gyOverlapL = std::max(gy0, row.y0);
        const int gyOverlapH = std::min(gy1, rowTop);
        if (gyOverlapL >= gyOverlapH) continue;
        if (gx1 <= rowLeft || gx0 >= rowRight) continue;
        blocked.emplace_back(std::max(gx0, rowLeft), std::min(gx1, rowRight));
    }

    std::sort(blocked.begin(), blocked.end(),
              [](const std::pair<int,int>& a, const std::pair<int,int>& b) {
                  return a.first < b.first;
              });

    std::vector<std::pair<int,int>> merged; // 合併重疊區間
    for (const auto& interval : blocked) {
        if (merged.empty() || interval.first > merged.back().second) {
            merged.push_back(interval);
        } else {
            merged.back().second = std::max(merged.back().second, interval.second);
        }
    }

    std::vector<RowSegment> segments;
    segments.reserve(merged.size() + 1);

    int cursor = rowLeft;
    for (const auto& interval : merged) {
        const int blockL = interval.first;
        const int blockR = interval.second;
        if (blockR <= cursor) continue;

        const int segRight = roundDownToSite(std::min(blockL, rowRight), row.stepX, row.x0);
        if (segRight > cursor) {
            RowSegment seg;
            seg.row = &row;
            seg.xl = cursor;
            seg.xh = segRight;
            segments.push_back(seg);
        }
        cursor = roundUpToSite(std::max(cursor, std::min(blockR, rowRight)), row.stepX, row.x0);
        if (cursor >= rowRight) break;
    }
    if (cursor < rowRight) {
        RowSegment seg;
        seg.row = &row;
        seg.xl = std::max(cursor, rowLeft);
        seg.xh = rowRight;
        if (seg.xh > seg.xl) segments.push_back(seg);
    }

    assignMovableToSegments(row, movable, segments);
    for (RowSegment& seg : segments) {
        if (!seg.components.empty()) out.push_back(seg);
    }
}

// 把 movable cell 指派到 segment 裡
void SingleRowDP::assignMovableToSegments(const Row& row,
                                          const std::vector<Component*>& movable,
                                          std::vector<RowSegment>& segments) const {
    (void)row;
    if (segments.empty()) return;

    std::vector<Component*> movableSorted = movable;
    std::sort(movableSorted.begin(), movableSorted.end(),
              [](const Component* a, const Component* b) { return a->x < b->x; });

    for (Component* comp : movableSorted) {
        const int width = componentWidthDBU(*comp);
        const int right = comp->x + width;
        bool assigned = false;
        for (RowSegment& seg : segments) {
            if (comp->x >= seg.xl && right <= seg.xh) {
                seg.components.push_back(comp);
                assigned = true;
                break;
            }
        }
        if (!assigned) {
            RowSegment* bestSeg = nullptr;
            int bestDist = std::numeric_limits<int>::max();
            for (RowSegment& seg : segments) {
                const int center = (seg.xl + seg.xh) / 2;
                const int dist = std::abs(comp->x - center);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestSeg = &seg;
                }
            }
            if (bestSeg) bestSeg->components.push_back(comp);
        }
    }

    for (RowSegment& seg : segments) {
        std::sort(seg.components.begin(), seg.components.end(),
                  [](const Component* a, const Component* b) { return a->x < b->x; });
    }
}

// void SingleRowDP::placeSegment(RowSegment& segment) const {
//     if (!segment.row) return;
//     if (segment.components.empty()) return;

//     const int siteWidth = segment.row->stepX;
//     if (siteWidth <= 0) return;

//     const int segLeft = segment.xl;
//     const int segRight = segment.xh;
//     if (segRight <= segLeft) return;

//     std::vector<Cluster> clusters;
//     clusters.reserve(segment.components.size());

//     for (Component* comp : segment.components) {
//         const int widthSites = componentWidthSites(*comp, siteWidth);
//         if (widthSites <= 0) continue;
//         const int widthDBU = widthSites * siteWidth;

//         Cluster cluster;
//         cluster.width_sites = widthSites;
//         cluster.site_width = siteWidth;
//         cluster.weight_sum = static_cast<double>(widthDBU);
//         cluster.target_sum = cluster.weight_sum * static_cast<double>(comp->x);
//         cluster.components.push_back(comp);
//         updateClusterPlacement(cluster, segLeft, segRight);

//         clusters.push_back(cluster);

//         while (clusters.size() >= 2) {
//             Cluster& curr = clusters.back();
//             Cluster& prev = clusters[clusters.size() - 2];
//             const int prevRight = prev.placed_x + prev.width_sites * prev.site_width;
//             if (prevRight > curr.placed_x) {
//                 prev.width_sites += curr.width_sites;
//                 prev.weight_sum += curr.weight_sum;
//                 prev.target_sum += curr.target_sum;
//                 prev.components.insert(prev.components.end(),
//                                        curr.components.begin(),
//                                        curr.components.end());
//                 updateClusterPlacement(prev, segLeft, segRight);
//                 clusters.pop_back();
//             } else {
//                 break;
//             }
//         }
//     }

//     for (Cluster& cluster : clusters) {
//         int cursor = cluster.placed_x;
//         for (Component* comp : cluster.components) {
//             const int widthSites = componentWidthSites(*comp, siteWidth);
//             if (widthSites <= 0) continue;
//             const int widthDBU = widthSites * siteWidth;
//             comp->x = cursor;
//             comp->y = segment.row->y0;
//             cursor += widthDBU;
//         }
//     }
// }

const Row* SingleRowDP::findRowForComponent(const Component& comp) const {
    auto it = row_by_y_.find(comp.y);
    if (it != row_by_y_.end()) return it->second;
    return nullptr;
}

int SingleRowDP::componentWidthDBU(const Component& comp) const {
    const Macro* macro = db_.findMacro(comp.macroName);
    if (!macro) return 0;
    if (isVerticalOrientation(comp.orient)) {
        return macro->height_dbu;
    }
    return macro->width_dbu;
}

// int SingleRowDP::componentWidthSites(const Component& comp, int siteWidth) const {
//     if (siteWidth <= 0) return 0;
//     const int width = componentWidthDBU(comp);
//     if (width <= 0) return 0;
//     return (width + siteWidth - 1) / siteWidth;
// }

// int SingleRowDP::siteAlignedLeft(double value, int siteWidth, int minLeft, int maxLeft) const {
//     if (maxLeft < minLeft) maxLeft = minLeft;
//     if (siteWidth <= 0) return minLeft;

//     int aligned = static_cast<int>(std::llround(value / siteWidth)) * siteWidth;
//     if (aligned < minLeft) aligned = minLeft;
//     if (aligned > maxLeft) aligned = maxLeft;

//     int offset = (aligned - minLeft) % siteWidth;
//     if (offset < 0) offset += siteWidth;
//     aligned -= offset;
//     if (aligned < minLeft) aligned = minLeft;
//     if (aligned > maxLeft) aligned = maxLeft;
//     return aligned;
// }

// void SingleRowDP::updateClusterPlacement(Cluster& cluster, int segLeft, int segRight) const {
//     const int totalWidth = cluster.width_sites * cluster.site_width;
//     if (totalWidth <= 0) {
//         cluster.placed_x = segLeft;
//         return;
//     }
//     const double denom = (cluster.weight_sum > 0.0) ? cluster.weight_sum : 1.0;
//     const double ideal = cluster.target_sum / denom;
//     const int maxLeft = std::max(segLeft, segRight - totalWidth);
//     cluster.placed_x = siteAlignedLeft(ideal, cluster.site_width, segLeft, maxLeft);
// }
