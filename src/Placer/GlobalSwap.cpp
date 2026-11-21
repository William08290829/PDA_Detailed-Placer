#include "GlobalSwap.hpp"
#include "../Parser/Parser.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <random>
#include <ctime>
#include <functional>

namespace {

void insertSites(std::vector<int>& freeSites, int startPos, int step, int count) {
    if (step <= 0 || count <= 0) return;
    for (int i = 0; i < count; ++i) {
        const int pos = startPos + i * step;
        auto it = std::lower_bound(freeSites.begin(), freeSites.end(), pos);
        if (it == freeSites.end() || *it != pos) {
            freeSites.insert(it, pos);
        }
    }
}

bool eraseSites(std::vector<int>& freeSites, int startPos, int step, int count) {
    if (step <= 0 || count <= 0) return false;
    bool ok = true;
    for (int i = 0; i < count; ++i) {
        const int pos = startPos + i * step;
        auto it = std::lower_bound(freeSites.begin(), freeSites.end(), pos);
        if (it != freeSites.end() && *it == pos) {
            freeSites.erase(it);
        } else {
            ok = false;
        }
    }
    return ok;
}

void eraseComponentPtr(std::vector<Component*>& vec, Component* target) {
    auto it = std::find(vec.begin(), vec.end(), target);
    if (it != vec.end()) vec.erase(it);
}

void insertComponentPtrSorted(std::vector<Component*>& vec, Component* target) {
    auto cmp = [](Component* lhs, Component* rhs) {
        if (lhs->x != rhs->x) return lhs->x < rhs->x;
        if (lhs->y != rhs->y) return lhs->y < rhs->y;
        return lhs < rhs;
    };
    auto it = std::lower_bound(vec.begin(), vec.end(), target, cmp);
    vec.insert(it, target);
}

void removeComponentFromBin(SegIndex& seg, Component* comp, int binId) {
    if (!comp) return;
    if (binId < 0 || binId >= static_cast<int>(seg.bins.size())) return;

    auto& bucket = seg.bins[binId];
    auto it = std::find(bucket.begin(), bucket.end(), comp);
    if (it != bucket.end()) bucket.erase(it);
}

bool isVerticalOrientation(const std::string& orient) {
    return orient == "E" || orient == "W" || orient == "FE" || orient == "FW";
}

void removeValue(int value, int& minVal, int& secMinVal, int& cntMinVal,
                              int& maxVal, int& secMaxVal, int& cntMaxVal) {
    if (value == minVal) {
        if (cntMinVal > 1) {
            --cntMinVal;
        } else {
            minVal = secMinVal;
            cntMinVal = 1;
            secMinVal = minVal;
        }
    }
    if (value == maxVal) {
        if (cntMaxVal > 1) {
            --cntMaxVal;
        } else {
            maxVal = secMaxVal;
            cntMaxVal = 1;
            secMaxVal = maxVal;
        }
    }
}
void addValue (int value, int& minVal, int& secMinVal, int& cntMinVal,
                           int& maxVal, int& secMaxVal, int& cntMaxVal) {
    if (value < minVal) {
        secMinVal = minVal;
        minVal = value;
        cntMinVal = 1;
    } else if (value == minVal) {
        ++cntMinVal;
    } else if (value < secMinVal) {
        secMinVal = value;
    }

    if (value > maxVal) {
        secMaxVal = maxVal;
        maxVal = value;
        cntMaxVal = 1;
    } else if (value == maxVal) {
        ++cntMaxVal;
    } else if (value > secMaxVal) {
        secMaxVal = value;
    }
}


} // namespace


static inline int cellWidthDBU(const PlacementDB& /*db*/, const Component& c) {
    return c.width_dbu;   // Parser 已預先存好（找不到 macro 時為 0）
}

// 初始 threshold：小設計先做大改善再逐步放寬；大設計直接收所有正改善
// 執行輪數與處理的 cell 數不再寫死，改由 Timer 的 deadline 決定
static inline long long initialThreshold(int numComps) {
    return (numComps <= 100000) ? 400 : 0;
}

// 對於所有上邊界和下邊界 找出中間兩個點
static std::pair<int,int> twoMiddleInterval(const std::vector<int>& L, const std::vector<int>& R) {
    const int m = (int)L.size();
    if (m == 0) return std::make_pair(0,-1);
    std::vector<int> E; 
    E.reserve(2*m);
    for (int i=0;i<m;++i){ E.push_back(L[i]); E.push_back(R[i]); }
    const int kL = m-1, kR = m; // 0-based
    std::nth_element(E.begin(), E.begin()+kL, E.end()); // 找第 kL 小
    int left = E[kL];
    std::nth_element(E.begin(), E.begin()+kR, E.end()); // 找第 kR 小
    int right = E[kR];
    if (left > right) std::swap(left, right);
    return std::make_pair(left, right);
}

GlobalSwap::GlobalSwap(PlacementDB& db, const Timer* timer, double deadlineSec)
    : db_(db), timer_(timer), deadlineSec_(deadlineSec) { 
    buildBinIndex(db_, db_.rowSegments, 16, seg_indices_, comp_locs_);
    fixed_blocks_.clear();
    for (const Component& c : db_.components) {
        if (!c.fixed) continue;
        const Macro* m = db_.findMacro(c.macroName);
        if (!m) continue;
        if (m->klass == "CORE") continue;
        int width = m->width_dbu;
        int height = m->height_dbu;
        if (isVerticalOrientation(c.orient)) std::swap(width, height);
        FixedBlock fb{ c.x, c.x + width, c.y, c.y + height };
        fixed_blocks_.push_back(fb);
    }
}

void GlobalSwap::run() {

    std::vector<Component*> order;
    order.reserve(db_.components.size());
    for (auto& c : db_.components) {
        if (!c.fixed) order.push_back(&c);
    }
    // random shuffle
    std::mt19937 rng(123);

    const int MaxPasses = 10;   // 上限；實際通常由收斂或 deadline 先結束
    long long threshold = initialThreshold(static_cast<int>(order.size()));
    bool outOfTime = false;
    const long long minThreshold = 0;

    // 建立 component optimal region cache
    compORs.clear();
    compORs.resize(db_.components.size());
    for (const Component& c : db_.components) {
        compORs[c.index] = findOptimalRegion(c);
    }

    int pass = 0;
    while (pass < MaxPasses && !outOfTime) {
        std::cout << "[GlobalSwap] Pass " << pass << " start" << std::endl;

        std::vector<Component*> cellCandidates;
        std::vector<SlotCandidate> slotCandidates;
        // random shuffle
        std::shuffle(order.begin(), order.end(), rng);

        // std::vector<std::pair<Component*, long long>> ranked;
        // ranked.reserve(order.size());
        // for (Component* comp : order) {
        //     ranked.emplace_back(comp, componentHPWL(*comp));
        // }
        // std::sort(ranked.begin(), ranked.end(),
        //           [](const std::pair<Component*, long long>& lhs,
        //              const std::pair<Component*, long long>& rhs) {
        //               if (lhs.second != rhs.second) return lhs.second > rhs.second;
        //               return lhs.first->index < rhs.first->index;
        //           });
        // order.clear();
        // for (const auto& entry : ranked) order.push_back(entry.first);

        bool passImproved = false;

        // ---- Global Swap + Vertical Swap（逐顆 cell）----
        auto runGlobalSwapStep = [&]() -> bool {
        bool gsImproved = false;
        size_t numProcessed = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            if ((i & 255) == 0 && timeUp()) { outOfTime = true; break; }
            ++numProcessed;
            Component* comp = order[i];
            bool compImproved = false;

            Region optRegion = compORs[comp->index];
            if (optRegion.empty()) continue;

            cellCandidates.clear();
            slotCandidates.clear();
            gatherCandidates(*comp, optRegion, cellCandidates, slotCandidates);

            if (useBestImprovement_) {
                // Best-improvement：評估 optimal region 內所有空位與可交換的 cell，取 benefit 最大者
                const SlotCandidate* bestSlot = nullptr;
                Component* bestCell = nullptr;
                long long bestBenefit = threshold;      // 必須嚴格大於 threshold 才採用
                for (const SlotCandidate& slot : slotCandidates) {
                    const SegIndex* si = slot.seg;
                    if (!si) continue;
                    long long benefit = calBenefit(*comp, slot.position, si->seg->row->y0);
                    if (benefit > bestBenefit) { bestBenefit = benefit; bestSlot = &slot; bestCell = nullptr; }
                }
                const int compW = cellWidthDBU(db_, *comp);
                for (Component* other : cellCandidates) {
                    if (other == comp || other->fixed) continue;
                    if (compW != cellWidthDBU(db_, *other)) continue;
                    long long benefit = calBenefit(*comp, *other);
                    if (benefit > bestBenefit) { bestBenefit = benefit; bestCell = other; bestSlot = nullptr; }
                }
                if (bestSlot && applySlotMove(*comp, *bestSlot)) compImproved = true;
                else if (bestCell && applyCellSwap(*comp, *bestCell)) compImproved = true;
            } else {
                // First-improvement（原本的做法）：找到第一個 benefit > threshold 就執行
                for (const SlotCandidate& slot : slotCandidates) {
                    const SegIndex* si = slot.seg;
                    if (!si) continue;
                    long long benefit = calBenefit(*comp, slot.position, si->seg->row->y0);
                    if (benefit > threshold && applySlotMove(*comp, slot)) { compImproved = true; break; }
                }
                if (!compImproved) {
                    for (Component* other : cellCandidates) {
                        if (other == comp || other->fixed) continue;
                        if (cellWidthDBU(db_, *comp) != cellWidthDBU(db_, *other)) continue;
                        long long benefit = calBenefit(*comp, *other);
                        if (benefit > threshold && applyCellSwap(*comp, *other)) { compImproved = true; break; }
                    }
                }
            }
            if (compImproved) {
                gsImproved = true;
                continue;
            }

            // Vertical Swap
            if (VerticalSwap(*comp)) {
                gsImproved = true;
            }

        }   // for each component

        std::cout << "[GlobalSwap] Pass " << pass << ": processed " << numProcessed
                  << " / " << order.size() << " cells, elapsed "
                  << (timer_ ? timer_->totalElapsedSec() : 0.0) << "s" << std::endl;
        return gsImproved;
        };

        // ---- 依 passOrder_ 執行各步驟，每步前後檢查時間 ----
        for (char step : passOrder_) {
            if (outOfTime) break;
            bool stepImproved = false;
            switch (step) {
                case 'G': stepImproved = runGlobalSwapStep(); break;
                case 'I': stepImproved = useISM_ && IndependentSetMatching(); break;
                case 'L': stepImproved = LocalReordering(); break;
                case 'C': stepImproved = useClustering_ && SegmentClustering(); break;
                default: break;
            }
            if (stepImproved) passImproved = true;
            if (timeUp()) outOfTime = true;
        }
        {   long long tot = 0;
            for (const NetBoundary& nb : db_.netsBoundingBoxs)
                tot += static_cast<long long>(nb.xmax - nb.xmin) + static_cast<long long>(nb.ymax - nb.ymin);
            std::cout << "[PassHPWL] pass " << pass << " t=" << (timer_ ? timer_->totalElapsedSec() : 0.0)
                      << " cpu=" << static_cast<double>(std::clock()) / CLOCKS_PER_SEC
                      << " HPWL=" << tot << std::endl; }

        // std::cout << "[GlobalSwap] Pass " << pass
        //           << (passImproved ? " improved" : " no improvement")
        //           << " (threshold=" << threshold << ")" << std::endl;

        if (!passImproved) {
            if (threshold > minThreshold) {
                threshold = std::max(minThreshold, threshold / 2);
            } else {
                break;
            }
        } 

        ++pass;
    }
    std::cout << "[Placer] Finished" << (outOfTime ? " (time budget reached)." : ".") << std::endl;
}

void GlobalSwap::buildBinIndex(const PlacementDB& db,
                   const std::vector<RowSegment>& segs, 
                   int binSites,                        
                   std::vector<SegIndex>& out,
                   std::unordered_map<Component*, CompLoc>& compLoc)
{
    out.clear();
    compLoc.clear();
    out.reserve(segs.size());

    for (const RowSegment& rs : segs) {
        SegIndex si;
        si.seg = &rs;
        si.siteWidth = rs.row->stepX;
        si.binSites  = binSites;
        const int width = rs.xh - rs.xl;
        const int BW = std::max(1, si.binSites * si.siteWidth); // bin 寬度 (DBU)
        si.numBins = std::max(1, (width + BW - 1) / BW);    // 根據 segment 寬度決定 bin 數
        si.bins.assign(si.numBins, {});

        // 找尋空位
        const int totalSites = width / si.siteWidth;
        std::vector<bool> occupied(totalSites, false);
        // 標記被佔用的 site
        for (Component* c : rs.components) {
            const int cWidth = cellWidthDBU(db, *c);
            if (cWidth <= 0) continue;

            const int cSites = (cWidth + si.siteWidth - 1) / si.siteWidth; // cell 佔用幾個 site
            const int offset = (c->x - rs.xl) / si.siteWidth;   // cell 在 segment 內的 site 偏移量
            for (int s = 0; s < cSites; ++s) {
                int siteIdx = offset + s;
                if (siteIdx >= 0 && siteIdx < totalSites) {
                    occupied[siteIdx] = true;
                }
            }
        }
        // 記錄 free sites
        si.freeSites.clear();
        for (int s = 0; s < totalSites; ++s) {
            if (!occupied[s]) {
                si.freeSites.push_back(rs.xl + s * si.siteWidth);
            }
        }

        out.push_back(std::move(si));
    }

    // 把 segment 內的 cells 依 x 丟進 bin
    for (SegIndex& si : out) {
        for (Component* c : si.seg->components) {
            if (c->fixed) continue; // 可省

            const int x0 = c->x, x1 = c->x + cellWidthDBU(db, *c);
            // 要求 cell 完整落在段內
            if (x0 < si.seg->xl || x1 > si.seg->xh) continue;
            const int b = si.binOf(c->x);
            si.bins[b].push_back(c);
            compLoc[c] = CompLoc{ &si, b };
        }
    }
}

Region GlobalSwap::findOptimalRegion(const Component& comp) const {
    int compIdx = comp.index;
    const std::vector<int>& netIndices = db_.compIdx2NetIdx[compIdx];

    if (netIndices.empty()) {
        int yB = std::numeric_limits<int>::max(), yT = -std::numeric_limits<int>::max();
        for (const Row& r: db_.rows){ yB=std::min(yB,r.y0); yT=std::max(yT,r.y0); }
        return Region{ db_.die.xl, db_.die.xh, yB, yT };
    }

    std::vector<int> Lx, Rx, Ly, Ry;
    Lx.reserve(netIndices.size()); Rx.reserve(netIndices.size());
    Ly.reserve(netIndices.size()); Ry.reserve(netIndices.size());

    for (int netIdx : netIndices) {
        const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
        // X
        int lx = (comp.x == nb.xmin && nb.cntMinX==1) ? nb.xmin2 : nb.xmin; // if min x 是自己，改用第二小
        int rx = (comp.x == nb.xmax && nb.cntMaxX==1) ? nb.xmax2 : nb.xmax;
        Lx.push_back(lx); Rx.push_back(rx);
        // y 去掉自己
        int by = (comp.y == nb.ymin && nb.cntMinY==1) ? nb.ymin2 : nb.ymin;
        int ty = (comp.y == nb.ymax && nb.cntMaxY==1) ? nb.ymax2 : nb.ymax;
        Ly.push_back(by); Ry.push_back(ty);
    }

    std::pair<int,int> Ix = twoMiddleInterval(Lx, Rx);
    std::pair<int,int> Iy = twoMiddleInterval(Ly, Ry);

    return Region{ Ix.first, Ix.second, Iy.first, Iy.second };
}

void GlobalSwap::gatherCandidates(const Component &comp, Region& OR,
                                  std::vector<Component*>& cellOut,
                                  std::vector<SlotCandidate>& slotOut) const {
    cellOut.clear();
    slotOut.clear(); 

    for (const SegIndex& si : seg_indices_) {
        const Row* row = si.seg->row;
        if (row->y0 < OR.yl || row->y0 > OR.yh) continue;   // row 不在 OR 範圍內

        int L = std::max(si.seg->xl, OR.xl);    // segment 和 OR 的交集
        int R = std::min(si.seg->xh, OR.xh);    // segment 和 OR 的交集
        if (R < L) continue;                 // 沒有交集就跳過

        // 找空位
        const int siteWidth = si.siteWidth;
        const auto& sites = si.freeSites;
        const int compWidth = cellWidthDBU(db_, comp);
        const int neededSites = (compWidth + siteWidth - 1) / siteWidth;

        // 候選位置的寬高只和 (comp, row) 有關，與 pos 無關：移到迴圈外只算一次
        int targetWidth = compWidth;
        int targetHeight = 0;
        if (comp.hasMacro) {
            targetWidth = comp.width_dbu;
            targetHeight = comp.height_dbu;
            if (isVerticalOrientation(row->orient)) std::swap(targetWidth, targetHeight);
        }
        if (targetHeight == 0) {
            auto siteIt = db_.sites.find(row->siteName);
            if (siteIt != db_.sites.end()) targetHeight = siteIt->second.height_dbu;
        }
        if (targetHeight == 0) targetHeight = siteWidth;

        // freeSites 由小到大排序：用二分搜尋直接跳到 >= L 的第一個空位，超過 R 即停止，
        // 只考慮 optimal region 內的空位（與下方找 cell 的 [L, R] 條件一致）
        const size_t firstIdx = static_cast<size_t>(
            std::lower_bound(sites.begin(), sites.end(), L) - sites.begin());
        for (size_t idx = firstIdx; idx < sites.size(); ++idx) {
            int pos = sites[idx];
            if (pos > R) break;

            bool canPlace = true;
            for (int s = 1; s < neededSites; ++s) { // 如果需要多個 site, 挑選連續的
                size_t nextIdx = idx + s;
                if (nextIdx >= sites.size() ||
                    sites[nextIdx] != pos + siteWidth * s) {    // not continuous
                    canPlace = false;
                    break;
                }
            }
            if (!canPlace) continue;

            const int candidateXl = pos;
            const int candidateXh = pos + targetWidth;
            const int candidateYl = row->y0;
            const int candidateYh = row->y0 + targetHeight;
            bool overlapBlock = false;
            for (const FixedBlock& fb : fixed_blocks_) {
                if (candidateXl < fb.xh && candidateXh > fb.xl &&
                    candidateYl < fb.yh && candidateYh > fb.yl) {
                    overlapBlock = true;
                    break;
                }
            }
            if (overlapBlock) continue;

            slotOut.push_back(SlotCandidate{&si, pos, static_cast<int>(idx)});
        }
        // 找 cell
        int bL = si.binOf(L) - rangeBins_;
        if (bL < 0) bL = 0;
        int bR = si.binOf(R - 1) + rangeBins_;
        if (bR >= si.numBins) bR = si.numBins - 1;
        for (int b = bL; b <= bR; ++b) {
            const auto& vec = si.bins[b];
            for (Component* c : vec) {
                if (c->x >= L && c->x <= R) {
                    if (cellWidthDBU(db_, *c) != compWidth) continue;
                    cellOut.push_back(c);
                }
            }
        }
    }
}

long long GlobalSwap::componentHPWL(const Component& comp) const {
    if (comp.index < 0 || static_cast<size_t>(comp.index) >= db_.compIdx2NetIdx.size()) return 0;
    const std::vector<int>& nets = db_.compIdx2NetIdx[comp.index];
    long long total = 0;
    for (int netIdx : nets) {
        if (netIdx < 0 || static_cast<size_t>(netIdx) >= db_.netsBoundingBoxs.size()) continue;
        const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
        total += static_cast<long long>(nb.xmax - nb.xmin) +
                 static_cast<long long>(nb.ymax - nb.ymin);
    }
    return total;
}

bool GlobalSwap::overlapsFixedBlock(int xl, int xh, int yl, int yh) const {
    for (const FixedBlock& fb : fixed_blocks_) {
        if (xl < fb.xh && xh > fb.xl && yl < fb.yh && yh > fb.yl) {
            std::cout << "[Debug] overlap move region [" << xl << "," << xh
                      << "] x [" << yl << "," << yh << "] with block ["
                      << fb.xl << "," << fb.xh << "] x [" << fb.yl << "," << fb.yh << "]"
                      << std::endl;
            return true;
        }
    }
    return false;
}

bool GlobalSwap::applySlotMove(Component& comp, const SlotCandidate& slot) {
    if (comp.fixed) {
        std::cout << "[GlobalSwap] applySlotMove fail: " << comp.instName << " is fixed\n";
        return false;
    }
    SegIndex* newSeg = const_cast<SegIndex*>(slot.seg);
    if (!newSeg || !newSeg->seg || !newSeg->seg->row) {
        std::cout << "[GlobalSwap] applySlotMove fail: invalid segment for " << comp.instName << "\n";
        return false;
    }

    const int compWidth = cellWidthDBU(db_, comp);
    if (compWidth <= 0) {
        std::cout << "[GlobalSwap] applySlotMove fail: width <= 0 for " << comp.instName << "\n";
        return false;
    }

    const int siteWidth = newSeg->siteWidth;
    if (siteWidth <= 0) {
        std::cout << "[GlobalSwap] applySlotMove fail: siteWidth <= 0 in row "
                  << newSeg->seg->row->name << "\n";
        return false;
    }

    // 新的comp位置
    const int newX = slot.position;
    const int newY = newSeg->seg->row->y0;
    // 如果位置沒變就不動
    if (newX == comp.x && newY == comp.y) {
        std::cout << "[GlobalSwap] applySlotMove fail: target equals current position for "
                  << comp.instName << "\n";
        return false;
    }

    const int neededSites = (compWidth + siteWidth - 1) / siteWidth;
    if (neededSites <= 0) {
        std::cout << "[GlobalSwap] applySlotMove fail: neededSites <= 0 for " << comp.instName << "\n";
        return false;
    }

    // 檢查新的位置是否有足夠空間
    for (int i = 0; i < neededSites; ++i) {
        const int pos = newX + i * siteWidth;
        auto it = std::lower_bound(newSeg->freeSites.begin(), newSeg->freeSites.end(), pos);
        if (it == newSeg->freeSites.end() || *it != pos) {
            std::cout << "[GlobalSwap] applySlotMove fail: slot " << pos
                      << " not free when placing " << comp.instName << "\n";
            return false;
        }
    }

    int targetWidth = compWidth;
    int targetHeight = 0;
    if (comp.hasMacro) {
        targetWidth = comp.width_dbu;
        targetHeight = comp.height_dbu;
    }
    if (targetHeight == 0) {
        auto siteIt = db_.sites.find(newSeg->seg->row->siteName);
        if (siteIt != db_.sites.end()) targetHeight = siteIt->second.height_dbu;
    }
    if (targetHeight == 0) targetHeight = siteWidth; // fallback
    std::string targetOrient = newSeg->seg->row->orient;
    if (isVerticalOrientation(targetOrient)) std::swap(targetWidth, targetHeight);
    const int targetXl = newX;
    const int targetXh = newX + targetWidth;
    const int targetYl = newY;
    const int targetYh = newY + targetHeight;
    if (overlapsFixedBlock(targetXl, targetXh, targetYl, targetYh)) {
        std::cout << "[GlobalSwap] applySlotMove fail: overlap fixed block for "
                  << comp.instName << "\n";
        return false;
    }

    CompLoc oldLoc{nullptr, -1};
    SegIndex* oldSeg = nullptr;
    auto locIt = comp_locs_.find(&comp);
    if (locIt != comp_locs_.end()) {
        oldLoc = locIt->second;
        oldSeg = oldLoc.seg;
    }

    const int oldX = comp.x;

    auto markRowDirty = [this](const Row* row) {
        if (!row) return;
        row_states_[row].dirty = true;
    };

    // Reserve target sites first so no other move can claim them.
    if (!eraseSites(newSeg->freeSites, newX, siteWidth, neededSites)) {
        std::cout << "[GlobalSwap] applySlotMove fail: unable to reserve target sites for "
                  << comp.instName << "\n";
        return false;
    }

    if (oldSeg) {
        removeComponentFromBin(*oldSeg, &comp, oldLoc.binId);
        RowSegment* oldRowSeg = const_cast<RowSegment*>(oldSeg->seg);
        if (oldRowSeg) {
            eraseComponentPtr(oldRowSeg->components, &comp);
            markRowDirty(oldRowSeg->row);
        }
    }

    comp.x = newX;
    comp.y = newY;
    if (newSeg->seg && newSeg->seg->row) {
        comp.orient = newSeg->seg->row->orient;
    }

    int newBin = newSeg->binOf(newX);
    insertComponentPtrSorted(newSeg->bins[newBin], &comp);
    comp_locs_[&comp] = CompLoc{ newSeg, newBin };

    RowSegment* newRowSeg = const_cast<RowSegment*>(newSeg->seg);
    if (newRowSeg) {
        insertComponentPtrSorted(newRowSeg->components, &comp);
        markRowDirty(newRowSeg->row);
    }

    if (oldSeg) {
        const int oldSiteWidth = oldSeg->siteWidth;
        const int oldSites = (compWidth + oldSiteWidth - 1) / oldSiteWidth;
        insertSites(oldSeg->freeSites, oldX, oldSiteWidth, oldSites);
    }

    if (comp.index >= 0 && static_cast<size_t>(comp.index) < db_.compIdx2NetIdx.size()) {
        const std::vector<int>& nets = db_.compIdx2NetIdx[comp.index];
        recomputeNetBoundaries(nets);
    }
    // 更新 optimal region cache
    if (comp.index >= 0 && static_cast<size_t>(comp.index) < compORs.size()) {
        compORs[comp.index] = findOptimalRegion(comp);
    }

    return true;
}

bool GlobalSwap::applyCellSwap(Component& a, Component& b) {
    if (&a == &b) {
        std::cout << "[GlobalSwap] applyCellSwap fail: same component provided\n";
        return false;
    }
    if (a.fixed || b.fixed) {
        std::cout << "[GlobalSwap] applyCellSwap fail: fixed component involved ("
                  << a.instName << ", " << b.instName << ")\n";
        return false;
    }

    auto locAIt = comp_locs_.find(&a);
    auto locBIt = comp_locs_.find(&b);
    if (locAIt == comp_locs_.end() || locBIt == comp_locs_.end()) {
        std::cout << "[GlobalSwap] applyCellSwap fail: component missing loc info ("
                  << a.instName << ", " << b.instName << ")\n";
        return false;
    }

    SegIndex* segA = locAIt->second.seg;
    SegIndex* segB = locBIt->second.seg;
    if (!segA || !segB || !segA->seg || !segB->seg || !segA->seg->row || !segB->seg->row) {
        std::cout << "[GlobalSwap] applyCellSwap fail: invalid segment info ("
                  << a.instName << ", " << b.instName << ")\n";
        return false;
    }

    const int widthA = cellWidthDBU(db_, a);
    const int widthB = cellWidthDBU(db_, b);
    if (widthA <= 0 || widthB <= 0) {
        std::cout << "[GlobalSwap] applyCellSwap fail: invalid cell width ("
                  << a.instName << "=" << widthA << ", " << b.instName << "=" << widthB << ")\n";
        return false;
    }
    if (widthA != widthB) {
        std::cout << "[GlobalSwap] applyCellSwap fail: width mismatch ("
                  << a.instName << " vs " << b.instName << ")\n";
        return false;
    }

    const int siteWidthA = segA->siteWidth;
    const int siteWidthB = segB->siteWidth;
    if (siteWidthA <= 0 || siteWidthB <= 0) {
        std::cout << "[GlobalSwap] applyCellSwap fail: invalid site width ("
                  << siteWidthA << ", " << siteWidthB << ")\n";
        return false;
    }
    if (siteWidthA != siteWidthB) {
        std::cout << "[GlobalSwap] applyCellSwap fail: site width mismatch\n";
        return false;
    }

    auto markRowDirty = [this](const Row* row) {
        if (!row) return;
        row_states_[row].dirty = true;
    };

    const int sites = (widthA + siteWidthA - 1) / siteWidthA;

    const int oldAX = a.x;
    const int oldAY = a.y;
    const int oldBX = b.x;
    const int oldBY = b.y;
    const int oldBinA = locAIt->second.binId;
    const int oldBinB = locBIt->second.binId;
    std::string oldOrientA = a.orient;
    std::string oldOrientB = b.orient;

    RowSegment* rowSegA = const_cast<RowSegment*>(segA->seg);
    RowSegment* rowSegB = const_cast<RowSegment*>(segB->seg);

    removeComponentFromBin(*segA, &a, oldBinA);
    removeComponentFromBin(*segB, &b, oldBinB);

    if (rowSegA) {
        eraseComponentPtr(rowSegA->components, &a);
        markRowDirty(rowSegA->row);
    }
    if (rowSegB) {
        eraseComponentPtr(rowSegB->components, &b);
        markRowDirty(rowSegB->row);
    }

    insertSites(segA->freeSites, oldAX, siteWidthA, sites);
    insertSites(segB->freeSites, oldBX, siteWidthB, sites);

    auto rollback = [&]() {
        eraseSites(segA->freeSites, oldAX, siteWidthA, sites);
        eraseSites(segB->freeSites, oldBX, siteWidthB, sites);
        insertComponentPtrSorted(segA->bins[oldBinA], &a);
        insertComponentPtrSorted(segB->bins[oldBinB], &b);
        comp_locs_[&a] = CompLoc{ segA, oldBinA };
        comp_locs_[&b] = CompLoc{ segB, oldBinB };
        if (rowSegA) insertComponentPtrSorted(rowSegA->components, &a);
        if (rowSegB) insertComponentPtrSorted(rowSegB->components, &b);
        a.x = oldAX; a.y = oldAY; a.orient = oldOrientA;
        b.x = oldBX; b.y = oldBY; b.orient = oldOrientB;
    };

    if (!eraseSites(segB->freeSites, oldBX, siteWidthB, sites)) {
        std::cout << "[GlobalSwap] applyCellSwap fail: unable to reserve target sites for " << a.instName << "\n";
        rollback();
        return false;
    }
    bool reservedA = true;

    if (!eraseSites(segA->freeSites, oldAX, siteWidthA, sites)) {
        std::cout << "[GlobalSwap] applyCellSwap fail: unable to reserve target sites for " << b.instName << "\n";
        if (reservedA) insertSites(segB->freeSites, oldBX, siteWidthB, sites);
        rollback();
        return false;
    }

    a.x = oldBX;
    a.y = oldBY;
    b.x = oldAX;
    b.y = oldAY;

    if (segB->seg && segB->seg->row) a.orient = segB->seg->row->orient;
    if (segA->seg && segA->seg->row) b.orient = segA->seg->row->orient;

    const int newBinA = segB->binOf(a.x);
    insertComponentPtrSorted(segB->bins[newBinA], &a);
    comp_locs_[&a] = CompLoc{ segB, newBinA };

    const int newBinB = segA->binOf(b.x);
    insertComponentPtrSorted(segA->bins[newBinB], &b);
    comp_locs_[&b] = CompLoc{ segA, newBinB };

    if (rowSegB) insertComponentPtrSorted(rowSegB->components, &a);
    if (rowSegA) insertComponentPtrSorted(rowSegA->components, &b);

    std::vector<int> nets;
    if (a.index >= 0 && static_cast<size_t>(a.index) < db_.compIdx2NetIdx.size()) {
        const auto& na = db_.compIdx2NetIdx[a.index];
        nets.insert(nets.end(), na.begin(), na.end());
    }
    if (b.index >= 0 && static_cast<size_t>(b.index) < db_.compIdx2NetIdx.size()) {
        const auto& nb = db_.compIdx2NetIdx[b.index];
        nets.insert(nets.end(), nb.begin(), nb.end());
    }
    recomputeNetBoundaries(nets);
    // 更新 optimal region cache
    if (a.index >= 0 && static_cast<size_t>(a.index) < compORs.size()) {
        compORs[a.index] = findOptimalRegion(a);
    }
    if (b.index >= 0 && static_cast<size_t>(b.index) < compORs.size()) {
        compORs[b.index] = findOptimalRegion(b);
    }

    return true;
}

void GlobalSwap::recomputeNetBoundaries(const std::vector<int>& netIndices) {
    if (netIndices.empty()) return;
    std::vector<int> uniq = netIndices;
    std::sort(uniq.begin(), uniq.end());
    uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
    for (int netIdx : uniq) {
        recomputeNetBoundary(netIdx);
    }
}

void GlobalSwap::recomputeNetBoundary(int netIdx) {
    if (netIdx < 0 || static_cast<size_t>(netIdx) >= db_.nets.size()) return;

    const Net& net = db_.nets[netIdx];

    int xmin = std::numeric_limits<int>::max();
    int xmax = std::numeric_limits<int>::min();
    int ymin = std::numeric_limits<int>::max();
    int ymax = std::numeric_limits<int>::min();
    int xmin2 = std::numeric_limits<int>::max();
    int xmax2 = std::numeric_limits<int>::min();
    int ymin2 = std::numeric_limits<int>::max();
    int ymax2 = std::numeric_limits<int>::min();
    int cntMinX = 0, cntMaxX = 0, cntMinY = 0, cntMaxY = 0;

    for (const NetPoint& pt : net.points) {
        int x = 0;
        int y = 0;
        bool valid = false;
        if (pt.type == NetPoint::INST) {
            if (pt.compIdx < 0) continue;
            const Component& c = db_.components[pt.compIdx];
            x = c.x;
            y = c.y;
            valid = true;
        } else {
            if (!pt.pinValid) continue;
            x = pt.pinX;
            y = pt.pinY;
            valid = true;
        }
        if (!valid) continue;

        if (x < xmin) { xmin2 = xmin; xmin = x; cntMinX = 1; }
        else if (x == xmin) { ++cntMinX; }
        else if (x < xmin2) { xmin2 = x; }

        if (x > xmax) { xmax2 = xmax; xmax = x; cntMaxX = 1; }
        else if (x == xmax) { ++cntMaxX; }
        else if (x > xmax2) { xmax2 = x; }

        if (y < ymin) { ymin2 = ymin; ymin = y; cntMinY = 1; }
        else if (y == ymin) { ++cntMinY; }
        else if (y < ymin2) { ymin2 = y; }

        if (y > ymax) { ymax2 = ymax; ymax = y; cntMaxY = 1; }
        else if (y == ymax) { ++cntMaxY; }
        else if (y > ymax2) { ymax2 = y; }
    }

    if (xmin == std::numeric_limits<int>::max()) {
        db_.netsBoundingBoxs[netIdx] = NetBoundary();
        return;
    }

    if (xmin2 == std::numeric_limits<int>::max()) xmin2 = xmin;
    if (xmax2 == std::numeric_limits<int>::min()) xmax2 = xmax;
    if (ymin2 == std::numeric_limits<int>::max()) ymin2 = ymin;
    if (ymax2 == std::numeric_limits<int>::min()) ymax2 = ymax;

    db_.netsBoundingBoxs[netIdx] = NetBoundary{ xmin, xmax, ymin, ymax,
                                                xmin2, xmax2, ymin2, ymax2,
                                                cntMinX, cntMaxX, cntMinY, cntMaxY };
}

long long GlobalSwap::calBenefit(const Component& a, const Component& b) const {
    auto hp = partialHPWL(a, b);
    return hp.first - hp.second;
}
long long GlobalSwap::calBenefit(const Component& a, int newX, int newY) const {
    auto hp = partialHPWL(a, newX, newY);
    return hp.first - hp.second;
}

// 對於 component a, b 計算 HPWL 變化
std::pair<long long, long long> GlobalSwap::partialHPWL(const Component& a, const Component& b) const {
    long long before = 0;
    long long after = 0;

    const int aIdx = a.index;
    const int bIdx = b.index;
    if (aIdx < 0 || bIdx < 0) return {0, 0};

    std::vector<int> nets = db_.compIdx2NetIdx[aIdx];
    const std::vector<int>& netsB = db_.compIdx2NetIdx[bIdx];
    nets.insert(nets.end(), netsB.begin(), netsB.end());
    std::sort(nets.begin(), nets.end());
    nets.erase(std::unique(nets.begin(), nets.end()), nets.end());

    const int ax = a.x;
    const int ay = a.y;
    const int bx = b.x;
    const int by = b.y;

    for (int netIdx : nets) {
        if (netIdx < 0 || static_cast<size_t>(netIdx) >= db_.nets.size()) continue;
        const Net& net = db_.nets[netIdx];
        const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];

        long long hpwlBefore = static_cast<long long>(nb.xmax - nb.xmin) +
                               static_cast<long long>(nb.ymax - nb.ymin);
        before += hpwlBefore;

        int minX = nb.xmin;
        int maxX = nb.xmax;
        int secMinX = nb.xmin2;
        int secMaxX = nb.xmax2;
        int cntMinX = nb.cntMinX;
        int cntMaxX = nb.cntMaxX;

        int minY = nb.ymin;
        int maxY = nb.ymax;
        int secMinY = nb.ymin2;
        int secMaxY = nb.ymax2;
        int cntMinY = nb.cntMinY;
        int cntMaxY = nb.cntMaxY;

        bool containsA = false;
        bool containsB = false;
        for (const NetPoint& pt : net.points) { // 檢查 net 有沒有包含 a 或 b
            if (pt.type != NetPoint::INST) continue;    
            if (pt.compIdx == aIdx) containsA = true;
            else if (pt.compIdx == bIdx) containsB = true;
            if (containsA && containsB) break;
        }

        if (containsA) {
            removeValue(ax, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
            removeValue(ay, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);
        }
        if (containsB) {
            removeValue(bx, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
            removeValue(by, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);
        }

        if (containsA) {
            addValue(bx, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
            addValue(by, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);
        }
        if (containsB) {
            addValue(ax, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
            addValue(ay, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);
        }

        if (minX > maxX) minX = maxX;
        if (minY > maxY) minY = maxY;

        long long hpwlAfter = static_cast<long long>(maxX - minX) +
                              static_cast<long long>(maxY - minY);
        after += hpwlAfter;
    }

    return {before, after};
}
// 對於 component a 移動到 (newX, newY) 後的 HPWL 變化
std::pair<long long, long long> GlobalSwap::partialHPWL(const Component& a, int newX, int newY) const {
    long long before = 0;
    long long after = 0;

    const int aIdx = a.index;
    if (aIdx < 0) return {0, 0};

    const std::vector<int>& nets = db_.compIdx2NetIdx[aIdx];
    const int ax = a.x;
    const int ay = a.y;

    auto removeValue = [](int value, int& minVal, int& secMinVal, int& cntMinVal,
                          int& maxVal, int& secMaxVal, int& cntMaxVal) {
        if (value == minVal) {
            if (cntMinVal > 1) {
                --cntMinVal;
            } else {
                minVal = secMinVal;
                cntMinVal = 1;
                secMinVal = minVal;
            }
        }
        if (value == maxVal) {
            if (cntMaxVal > 1) {
                --cntMaxVal;
            } else {
                maxVal = secMaxVal;
                cntMaxVal = 1;
                secMaxVal = maxVal;
            }
        }
    };

    auto addValue = [](int value, int& minVal, int& secMinVal, int& cntMinVal,
                       int& maxVal, int& secMaxVal, int& cntMaxVal) {
        if (value < minVal) {
            secMinVal = minVal;
            minVal = value;
            cntMinVal = 1;
        } else if (value == minVal) {
            ++cntMinVal;
        } else if (value < secMinVal) {
            secMinVal = value;
        }

        if (value > maxVal) {
            secMaxVal = maxVal;
            maxVal = value;
            cntMaxVal = 1;
        } else if (value == maxVal) {
            ++cntMaxVal;
        } else if (value > secMaxVal) {
            secMaxVal = value;
        }
    };

    for (int netIdx : nets) {
        if (netIdx < 0 || static_cast<size_t>(netIdx) >= db_.nets.size()) continue;
        const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];

        before += static_cast<long long>(nb.xmax - nb.xmin) +
                  static_cast<long long>(nb.ymax - nb.ymin);

        int minX = nb.xmin;
        int maxX = nb.xmax;
        int secMinX = nb.xmin2;
        int secMaxX = nb.xmax2;
        int cntMinX = nb.cntMinX;
        int cntMaxX = nb.cntMaxX;

        int minY = nb.ymin;
        int maxY = nb.ymax;
        int secMinY = nb.ymin2;
        int secMaxY = nb.ymax2;
        int cntMinY = nb.cntMinY;
        int cntMaxY = nb.cntMaxY;

        removeValue(ax, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
        removeValue(ay, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);

        addValue(newX, minX, secMinX, cntMinX, maxX, secMaxX, cntMaxX);
        addValue(newY, minY, secMinY, cntMinY, maxY, secMaxY, cntMaxY);

        if (minX > maxX) minX = maxX;
        if (minY > maxY) minY = maxY;

        after += static_cast<long long>(maxX - minX) +
                 static_cast<long long>(maxY - minY);
    }
    return {before, after};
}


// Vertical Swap
bool GlobalSwap::VerticalSwap(Component& comp) {
    Region optimalRegion = compORs[comp.index];
    if (optimalRegion.xl > optimalRegion.xh ||
        optimalRegion.yl > optimalRegion.yh || comp.fixed) {
        return false;
    }
    if (comp.y >= optimalRegion.yl && comp.y <= optimalRegion.yh) {
        return false; // already in optimal region
    }

    const Row* currRow = comp_locs_[&comp].seg->seg->row;
    if (!currRow) return false;

    size_t rowIdx = 0;
    while (rowIdx < db_.rows.size() && &db_.rows[rowIdx] != currRow) ++rowIdx;
    if (rowIdx == db_.rows.size()) return false;

    bool moveUp = (comp.y < optimalRegion.yl);
    const Row* targetRow = nullptr;
    if (moveUp) {
        if (rowIdx + 1 >= db_.rows.size()) return false;
        targetRow = &db_.rows[rowIdx + 1];
    } else {
        if (rowIdx == 0) return false;
        targetRow = &db_.rows[rowIdx - 1];
    }

    optimalRegion.yl = targetRow->y0;
    optimalRegion.yh = targetRow->y0;
    std::vector<Component*> cellCandidates;
    std::vector<SlotCandidate> slotCandidates;
    gatherCandidates(comp, optimalRegion, cellCandidates, slotCandidates);
    for (const SlotCandidate& slot : slotCandidates) {
        const SegIndex* si = slot.seg;
        if (!si) continue;
        long long benefit = calBenefit(comp, slot.position, targetRow->y0);
        if (benefit > 0) {
            bool success = applySlotMove(comp, slot);
            if (success) {
                // std::cout << "[VerticalSwap] Moved " << comp.instName << " to (" << comp.x << ", " << comp.y << ") with benefit " << benefit << "\n";
            }
            return true;
        }
    }

    for (Component* cell : cellCandidates) {
        if (!cell) continue;
        long long benefit = calBenefit(comp, *cell);
        if (benefit > 0) {
            bool success = applyCellSwap(comp, *cell);
            if (success) {
                // std::cout << "[VerticalSwap] Swapped " << comp.instName << " with " << cell->instName << " with benefit " << benefit << "\n";
                return true;
            }
        }
    }
    return false;
}

bool GlobalSwap::LocalReordering() {
    const int windowWidth = 3;
    bool improved = false;

    for (auto& seg : db_.rowSegments) {
        if (seg.components.size() < static_cast<size_t>(windowWidth)) continue;

        if (timeUp()) break;
        for (size_t start = 0; start + windowWidth <= seg.components.size(); ++start) {
            std::vector<Component*> batch(windowWidth);
            for (int i = 0; i < windowWidth; ++i) {
                batch[i] = seg.components[start + i];
            }

            auto reorderResult = enumeratePermutations(seg, batch);
            long long gain = reorderResult.first;
            const std::vector<Component*>& bestSeq = reorderResult.second;
            if (gain <= 0 || bestSeq.empty()) continue;

            const int startX = batch.front()->x;
            int cursor = startX;
            const int rowY = seg.row ? seg.row->y0 : (bestSeq.front() ? bestSeq.front()->y : 0);

            for (Component* comp : bestSeq) {
                if (!comp) continue;
                comp->x = cursor;
                if (seg.row) comp->y = rowY;
                cursor += cellWidthDBU(db_, *comp);
            }

            for (size_t i = 0; i < bestSeq.size(); ++i) {
                if (start + i < seg.components.size()) {
                    seg.components[start + i] = bestSeq[i];
                }
            }

            if (seg.row) {
                row_states_[seg.row].dirty = true;
            }

            std::vector<int> affectedNets;
            affectedNets.reserve(bestSeq.size() * 4);

            for (Component* comp : bestSeq) {
                if (!comp) continue;

                auto locIt = comp_locs_.find(comp);
                if (locIt != comp_locs_.end() && locIt->second.seg) {
                    SegIndex* segIdx = locIt->second.seg;
                    int oldBin = locIt->second.binId;
                    if (oldBin >= 0 && oldBin < static_cast<int>(segIdx->bins.size())) {
                        removeComponentFromBin(*segIdx, comp, oldBin);
                    }
                    int newBin = segIdx->binOf(comp->x);
                    insertComponentPtrSorted(segIdx->bins[newBin], comp);
                    locIt->second.binId = newBin;
                }

                if (comp->index >= 0 &&
                    static_cast<size_t>(comp->index) < db_.compIdx2NetIdx.size()) {
                    const auto& nets = db_.compIdx2NetIdx[comp->index];
                    affectedNets.insert(affectedNets.end(), nets.begin(), nets.end());
                }

                if (comp->index >= 0 &&
                    static_cast<size_t>(comp->index) < compORs.size()) {
                    compORs[comp->index] = findOptimalRegion(*comp);
                }
            }

            recomputeNetBoundaries(affectedNets);
            std::sort(seg.components.begin(), seg.components.end(),
                      [](const Component* a, const Component* b) {
                          if (a->x != b->x) return a->x < b->x;
                          return a < b;
                      });

            improved = true;
            //std::cout << "[LocalReordering] Reordered components in segment at row "
             //         << (seg.row ? seg.row->y0 : 0) << " gain=" << gain << "\n";
        }
    }

    if (improved) {
        buildBinIndex(db_, db_.rowSegments, 16, seg_indices_, comp_locs_);
    }
    return improved;
}

std::pair<long long, std::vector<Component*>> GlobalSwap::enumeratePermutations(
    const RowSegment& seg,
    const std::vector<Component*>& batch) const {
    std::pair<long long, std::vector<Component*>> result{0, {}};
    if (batch.empty()) return result;

    const int startX = batch.front()->x;
    const int endX = batch.back()->x + cellWidthDBU(db_, *batch.back());

    std::vector<Component*> perm = batch;
    std::sort(perm.begin(), perm.end(), [](Component* a, Component* b) {
        return a->x < b->x;
    });

    do {
        long long benefit = calBatchBenefit(seg, perm, startX, endX);
        if (benefit > result.first) {
            result.first = benefit;
            result.second = perm;
        }
    } while (std::next_permutation(perm.begin(), perm.end(),
                                   [](Component* a, Component* b) {
                                       return a->x < b->x;
                                   }));

    return result;
}

long long GlobalSwap::calBatchBenefit(const RowSegment& seg,
                                      const std::vector<Component*>& batch,
                                      int startX,
                                      int endX) const {
    if (batch.empty()) return 0;

    int cursor = startX;
    for (const Component* comp : batch) {
        if (!comp) continue;
        cursor += cellWidthDBU(db_, *comp);
    }
    if (cursor > endX) return std::numeric_limits<long long>::min();
    if (startX < seg.xl || cursor > seg.xh) return std::numeric_limits<long long>::min();

    return evaluatePermutation(seg, batch, startX);
}

long long GlobalSwap::evaluatePermutation(const RowSegment& seg,
                                          const std::vector<Component*>& perm,
                                          int startX) const {
    if (perm.empty()) return 0;

    struct NewPlacement {
        const Component* comp;
        int x;
        int y;
    };

    std::vector<NewPlacement> placements;
    placements.reserve(perm.size());

    int cursor = startX;
    const int rowY = seg.row ? seg.row->y0 : 0;
    for (const Component* comp : perm) {
        if (!comp) continue;
        int width = cellWidthDBU(db_, *comp);
        int newY = seg.row ? rowY : comp->y;
        placements.push_back(NewPlacement{comp, cursor, newY});
        cursor += width;
    }

    auto lookupPlacement = [&](const Component* target) -> const NewPlacement* {
        for (const NewPlacement& np : placements) {
            if (np.comp == target) return &np;
        }
        return nullptr;
    };

    std::vector<int> nets;
    nets.reserve(perm.size() * 4);
    for (const Component* comp : perm) {
        if (!comp) continue;
        if (comp->index >= 0 &&
            static_cast<size_t>(comp->index) < db_.compIdx2NetIdx.size()) {
            const auto& list = db_.compIdx2NetIdx[comp->index];
            nets.insert(nets.end(), list.begin(), list.end());
        }
    }
    if (nets.empty()) return 0;
    std::sort(nets.begin(), nets.end());
    nets.erase(std::unique(nets.begin(), nets.end()), nets.end());

    long long before = 0;
    long long after = 0;

    for (int netIdx : nets) {
        if (netIdx < 0 ||
            static_cast<size_t>(netIdx) >= db_.nets.size() ||
            static_cast<size_t>(netIdx) >= db_.netsBoundingBoxs.size()) {
            continue;
        }

        const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
        before += static_cast<long long>(nb.xmax - nb.xmin) +
                  static_cast<long long>(nb.ymax - nb.ymin);

        const Net& net = db_.nets[netIdx];
        int minX = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min();
        int minY = std::numeric_limits<int>::max();
        int maxY = std::numeric_limits<int>::min();
        bool hasPoint = false;

        for (const NetPoint& pt : net.points) {
            int px = 0;
            int py = 0;
            bool valid = false;
            if (pt.type == NetPoint::INST) {
                if (pt.compIdx < 0) continue;
                const Component* cmp = &db_.components[pt.compIdx];
                if (const NewPlacement* np = lookupPlacement(cmp)) {
                    px = np->x;
                    py = np->y;
                } else {
                    px = cmp->x;
                    py = cmp->y;
                }
                valid = true;
            } else {
                if (!pt.pinValid) continue;
                px = pt.pinX;
                py = pt.pinY;
                valid = true;
            }
            if (!valid) continue;

            if (px < minX) minX = px;
            if (px > maxX) maxX = px;
            if (py < minY) minY = py;
            if (py > maxY) maxY = py;
            hasPoint = true;
        }

        if (!hasPoint) continue;
        after += static_cast<long long>(maxX - minX) +
                 static_cast<long long>(maxY - minY);
    }

    return before - after;
}

// ============================================================================
// Single-Segment Clustering（FastPlace-DP）
//
// 在每個 segment 內「維持 cell 的左右順序不變」，只調整水平位置來降低 HPWL：
//   1. 對每顆 cell i，取它每條 net 在「排除自己」後的 x 範圍 [lx, rx]。
//      cell 放在 x 時，該 net 的 x 方向 HPWL 增量為 dist(x, [lx, rx])，
//      所以 cell 的成本是一堆 dist 的和，最佳位置是所有 lx、rx 的中位數。
//   2. 由左到右處理 cell（類似 Abacus）：每顆 cell 先自成一個 cluster 並放到最佳位置；
//      若和左邊的 cluster 重疊就合併。cluster 內 cell 緊密相鄰，若 cell 在 cluster 內的
//      偏移為 off，則它的點換算成 cluster 起點座標為 (lx - off, rx - off)，
//      cluster 的最佳起點即為所有換算後點的中位數。
//   3. 上述模型假設同一 segment 的其他 cell 不動，屬於近似；因此每個 segment 算完後
//      用實際 net bounding box 重算 HPWL，只有真的變好才接受，否則還原。
// ============================================================================
namespace {
// 支援「整體平移」的中位數結構：兩個 heap（lo 為 max-heap、hi 為 min-heap），
// 實際值 = 儲存值 + shift，因此整個集合平移只需改 shift（合併 cluster 時用到）
struct MedianHeap {
    std::vector<long long> lo, hi;
    long long shift = 0;

    size_t size() const { return lo.size() + hi.size(); }

    void insert(long long actual) {
        const long long v = actual - shift;
        if (lo.empty() || v <= lo.front()) {
            lo.push_back(v); std::push_heap(lo.begin(), lo.end());
        } else {
            hi.push_back(v); std::push_heap(hi.begin(), hi.end(), std::greater<long long>());
        }
        while (lo.size() > hi.size() + 1) {
            std::pop_heap(lo.begin(), lo.end());
            hi.push_back(lo.back()); lo.pop_back();
            std::push_heap(hi.begin(), hi.end(), std::greater<long long>());
        }
        while (hi.size() > lo.size()) {
            std::pop_heap(hi.begin(), hi.end(), std::greater<long long>());
            lo.push_back(hi.back()); hi.pop_back();
            std::push_heap(lo.begin(), lo.end());
        }
    }

    // 中位數區間 [a, b]（偶數個點時區間內任一點都是最佳解）
    bool medianRange(long long& a, long long& b) const {
        if (lo.empty()) return false;
        a = lo.front() + shift;
        b = (lo.size() == hi.size()) ? hi.front() + shift : a;
        return true;
    }

    // 把 other 的所有點（實際值再加 delta）併入自己
    void absorb(const MedianHeap& other, long long delta) {
        for (long long v : other.lo) insert(v + other.shift + delta);
        for (long long v : other.hi) insert(v + other.shift + delta);
    }
};
} // namespace

bool GlobalSwap::SegmentClustering() {
    bool improved = false;
    long long totalGain = 0;
    int acceptedSegs = 0;

    struct Clu {
        int first = 0, last = 0;   // 在 cells 中的索引範圍
        long long W = 0;           // cluster 總寬 (DBU，已對齊 site)
        long long x = 0;           // cluster 起點
        MedianHeap pts;
    };

    std::vector<Component*> cells;
    std::vector<long long> widths, oldX, newX;
    std::vector<Clu> clusters;
    std::vector<int> affectedNets;

    for (auto& seg : db_.rowSegments) {
        if (timeUp()) break;
        if (!seg.row || seg.components.empty()) continue;
        const int siteW = seg.row->stepX;
        if (siteW <= 0) continue;
        const long long origin = seg.row->x0;

        std::sort(seg.components.begin(), seg.components.end(),
                  [](const Component* a, const Component* b) {
                      if (a->x != b->x) return a->x < b->x;
                      return a < b;
                  });
        cells.assign(seg.components.begin(), seg.components.end());
        const int n = static_cast<int>(cells.size());

        widths.resize(n); oldX.resize(n); newX.resize(n);
        long long totalW = 0;
        for (int i = 0; i < n; ++i) {
            const int w = cellWidthDBU(db_, *cells[i]);
            widths[i] = static_cast<long long>((w + siteW - 1) / siteW) * siteW;  // 對齊 site
            oldX[i] = cells[i]->x;
            totalW += widths[i];
        }
        if (totalW > seg.xh - seg.xl) continue;   // 理論上不會發生；保險起見跳過

        // ---- 由左到右建立 cluster ----
        clusters.clear();
        for (int i = 0; i < n; ++i) {
            Clu c;
            c.first = c.last = i;
            c.W = widths[i];
            const Component& comp = *cells[i];
            for (int netIdx : db_.compIdx2NetIdx[comp.index]) {
                if (db_.nets[netIdx].points.size() < 2) continue;
                const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
                const int lx = (comp.x == nb.xmin && nb.cntMinX == 1) ? nb.xmin2 : nb.xmin;
                const int rx = (comp.x == nb.xmax && nb.cntMaxX == 1) ? nb.xmax2 : nb.xmax;
                c.pts.insert(lx);
                c.pts.insert(rx);
            }
            clusters.push_back(std::move(c));

            // 放置最後一個 cluster，若與前一個重疊就合併後重新放置
            while (true) {
                Clu& cur = clusters.back();
                long long a, b;
                long long target = oldX[cur.first];                 // 沒有 net 時維持原位
                if (cur.pts.medianRange(a, b)) {
                    target = std::min(std::max(target, a), b);      // 中位數區間內，取最接近原位的點
                }
                long long lo = seg.xl, hi = seg.xh - cur.W;
                target = std::min(std::max(target, lo), hi);
                long long snapped = origin + ((target - origin) + siteW / 2) / siteW * siteW;   // 對齊 site
                if (snapped > hi) snapped -= siteW;
                if (snapped < lo) snapped += siteW;
                cur.x = snapped;

                if (clusters.size() < 2) break;
                Clu& prev = clusters[clusters.size() - 2];
                if (prev.x + prev.W <= cur.x) break;

                // 合併 cur 到 prev：cur 的點在新 cluster 中要再減掉 prev.W（偏移增加）
                // 小併大：把點數少的一方插入點數多的一方
                if (prev.pts.size() >= cur.pts.size()) {
                    prev.pts.absorb(cur.pts, -prev.W);
                } else {
                    MedianHeap big = std::move(cur.pts);
                    big.shift -= prev.W;
                    big.absorb(prev.pts, 0);
                    prev.pts = std::move(big);
                }
                prev.last = cur.last;
                prev.W += cur.W;
                clusters.pop_back();
            }
        }

        // ---- 依 cluster 位置計算新座標 ----
        bool anyChange = false;
        for (const Clu& c : clusters) {
            long long cursor = c.x;
            for (int i = c.first; i <= c.last; ++i) {
                newX[i] = cursor;
                cursor += widths[i];
                if (newX[i] != oldX[i]) anyChange = true;
            }
        }
        if (!anyChange) continue;

        // ---- 用實際 HPWL 驗證，沒變好就還原 ----
        affectedNets.clear();
        for (int i = 0; i < n; ++i) {
            if (newX[i] == oldX[i]) continue;
            const auto& nl = db_.compIdx2NetIdx[cells[i]->index];
            affectedNets.insert(affectedNets.end(), nl.begin(), nl.end());
        }
        std::sort(affectedNets.begin(), affectedNets.end());
        affectedNets.erase(std::unique(affectedNets.begin(), affectedNets.end()), affectedNets.end());

        auto sumHPWL = [&]() {
            long long s = 0;
            for (int netIdx : affectedNets) {
                const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
                s += static_cast<long long>(nb.xmax - nb.xmin) + static_cast<long long>(nb.ymax - nb.ymin);
            }
            return s;
        };
        const long long before = sumHPWL();
        for (int i = 0; i < n; ++i) cells[i]->x = static_cast<int>(newX[i]);
        recomputeNetBoundaries(affectedNets);
        const long long after = sumHPWL();

        if (after < before) {
            improved = true;
            totalGain += before - after;
            ++acceptedSegs;
            for (int i = 0; i < n; ++i) {
                if (newX[i] != oldX[i]) compORs[cells[i]->index] = findOptimalRegion(*cells[i]);
            }
            row_states_[seg.row].dirty = true;
        } else {
            for (int i = 0; i < n; ++i) cells[i]->x = static_cast<int>(oldX[i]);
            recomputeNetBoundaries(affectedNets);
        }
    }

    if (improved) {
        buildBinIndex(db_, db_.rowSegments, 16, seg_indices_, comp_locs_);
    }
    std::cout << "[Clustering] accepted " << acceptedSegs << " segments, HPWL gain " << totalGain << std::endl;
    return improved;
}

// ============================================================================
// Independent Set Matching（NTUplace3 / ABCDPlace 的循序 CPU 版本）
//
// 1. 以一顆種子 cell 為中心，在上下 ismRowRange_ 個 row、左右 ismXHalfSites_ 個 site
//    的視窗內，找寬度相同的可移動 cell，依距離由近到遠貪婪加入集合；
//    若某顆 cell 和集合內任一 cell 共用 net 就跳過（independent：彼此不共用 net）。
// 2. 因為集合內 cell 不共用 net，「cell i 放到 cell j 原本位置」的 HPWL 變化只和 i 有關，
//    可以獨立計算成 N×N 的 benefit 矩陣。
// 3. 解 linear assignment problem（匈牙利演算法），得到總 benefit 最大的排列。
// 4. 同寬度 cell 互換位置一定合法；套用後用實際 HPWL 驗證，沒變好就還原。
// ============================================================================
namespace {
// 匈牙利演算法（最小化，O(n^3)），cost 為 n×n（row-major），回傳 assign[i] = 指派給 i 的欄
std::vector<int> hungarianMin(const std::vector<long long>& cost, int n) {
    const long long INF = std::numeric_limits<long long>::max() / 4;
    std::vector<long long> u(n + 1, 0), v(n + 1, 0), minv(n + 1);
    std::vector<int> p(n + 1, 0), way(n + 1, 0);
    std::vector<char> used(n + 1);
    for (int i = 1; i <= n; ++i) {
        p[0] = i;
        int j0 = 0;
        std::fill(minv.begin(), minv.end(), INF);
        std::fill(used.begin(), used.end(), 0);
        do {
            used[j0] = 1;
            const int i0 = p[j0];
            long long delta = INF;
            int j1 = 0;
            for (int j = 1; j <= n; ++j) {
                if (used[j]) continue;
                const long long cur = cost[(i0 - 1) * n + (j - 1)] - u[i0] - v[j];
                if (cur < minv[j]) { minv[j] = cur; way[j] = j0; }
                if (minv[j] < delta) { delta = minv[j]; j1 = j; }
            }
            for (int j = 0; j <= n; ++j) {
                if (used[j]) { u[p[j]] += delta; v[j] -= delta; }
                else minv[j] -= delta;
            }
            j0 = j1;
        } while (p[j0] != 0);
        do { const int j1 = way[j0]; p[j0] = p[j1]; j0 = j1; } while (j0);
    }
    std::vector<int> assign(n, -1);
    for (int j = 1; j <= n; ++j) if (p[j] > 0) assign[p[j] - 1] = j - 1;
    return assign;
}
} // namespace

bool GlobalSwap::permuteSameWidthCells(const std::vector<Component*>& cells,
                                       const std::vector<int>& assign) {
    // 先把每個「位置」（= 目前 cells[j] 佔的地方）的所有資訊記下來，再一次寫入，
    // 這樣循環交換（A→B→C→A）也不會互相覆蓋
    struct Loc {
        int x, y;
        SegIndex* si; int binId;
        RowSegment* rs; size_t idxInRs; size_t idxInBin;
    };
    const size_t n = cells.size();
    std::vector<Loc> locs(n);
    for (size_t j = 0; j < n; ++j) {
        Component* c = cells[j];
        auto it = comp_locs_.find(c);
        if (it == comp_locs_.end() || !it->second.seg) return false;
        SegIndex* si = it->second.seg;
        RowSegment* rs = const_cast<RowSegment*>(si->seg);
        auto& bin = si->bins[it->second.binId];
        auto pr = std::find(rs->components.begin(), rs->components.end(), c);
        auto pb = std::find(bin.begin(), bin.end(), c);
        if (pr == rs->components.end() || pb == bin.end()) return false;
        locs[j] = Loc{ c->x, c->y, si, it->second.binId, rs,
                       static_cast<size_t>(pr - rs->components.begin()),
                       static_cast<size_t>(pb - bin.begin()) };
    }
    for (size_t i = 0; i < n; ++i) {
        const Loc& L = locs[assign[i]];
        Component* c = cells[i];
        c->x = L.x;
        c->y = L.y;
        c->orient = L.rs->row->orient;
        L.rs->components[L.idxInRs] = c;          // 同一個位置，排序不變
        L.si->bins[L.binId][L.idxInBin] = c;
        comp_locs_[c] = CompLoc{ L.si, L.binId };
        row_states_[L.rs->row].dirty = true;
    }
    return true;
}

bool GlobalSwap::IndependentSetMatching() {
    // row y0 -> row index；每個 row 的 SegIndex（依 xl 排序）
    std::unordered_map<int, int> rowIdxByY;
    for (size_t r = 0; r < db_.rows.size(); ++r) rowIdxByY[db_.rows[r].y0] = static_cast<int>(r);
    std::vector<std::vector<SegIndex*>> segsByRow(db_.rows.size());
    for (SegIndex& si : seg_indices_) {
        auto it = rowIdxByY.find(si.seg->row->y0);
        if (it != rowIdxByY.end()) segsByRow[it->second].push_back(&si);
    }
    for (auto& v : segsByRow)
        std::sort(v.begin(), v.end(), [](const SegIndex* a, const SegIndex* b) { return a->seg->xl < b->seg->xl; });

    std::vector<Component*> order;
    for (Component& c : db_.components) if (!c.fixed && comp_locs_.count(&c)) order.push_back(&c);
    static std::mt19937 rng(321);
    std::shuffle(order.begin(), order.end(), rng);

    std::vector<char> visited(db_.components.size(), 0);   // 本輪已經進過某個集合
    std::vector<int> netStamp(db_.nets.size(), 0);
    int stamp = 0;

    std::vector<std::pair<long long, Component*>> cands;
    std::vector<Component*> setCells;
    std::vector<long long> cost;
    std::vector<int> affectedNets;
    std::vector<IsmTarget> slots;
    std::vector<std::pair<long long, IsmTarget>> slotCands;

    long long totalGain = 0;
    int numSets = 0, numImproved = 0, numReverted = 0;
    long long sumSetSize = 0;
    bool improved = false;

    for (size_t s = 0; s < order.size(); ++s) {
        if ((s & 63) == 0 && timeUp()) break;
        Component* seed = order[s];
        if (visited[seed->index]) continue;
        if (ismSkipSeedInOR_) {
            const Region& orr = compORs[seed->index];
            if (!orr.empty() && seed->x >= orr.xl && seed->x <= orr.xh &&
                seed->y >= orr.yl && seed->y <= orr.yh) continue;   // 種子已在最佳區域內，不當種子
        }
        const int w = seed->width_dbu;
        if (w <= 0) continue;

        auto rit = rowIdxByY.find(seed->y);
        if (rit == rowIdxByY.end()) continue;
        const int r0 = rit->second;
        const int siteW = comp_locs_[seed].seg->siteWidth;
        const int xHalf = ismXHalfSites_ * siteW;

        // ---- 收集視窗內同寬度的候選 cell，依距離排序 ----
        cands.clear();
        for (int r = std::max(0, r0 - ismRowRange_);
             r <= std::min(static_cast<int>(db_.rows.size()) - 1, r0 + ismRowRange_); ++r) {
            for (SegIndex* si : segsByRow[r]) {
                if (si->seg->xh < seed->x - xHalf || si->seg->xl > seed->x + xHalf) continue;
                const int bL = si->binOf(seed->x - xHalf), bR = si->binOf(seed->x + xHalf);
                for (int b = bL; b <= bR; ++b) {
                    for (Component* c : si->bins[b]) {
                        if (c->fixed || c->width_dbu != w || visited[c->index]) continue;
                        if (std::abs(c->x - seed->x) > xHalf) continue;
                        const long long d = std::llabs(static_cast<long long>(c->x) - seed->x) +
                                            std::llabs(static_cast<long long>(c->y) - seed->y);
                        cands.emplace_back(d, c);
                    }
                }
            }
        }
        std::sort(cands.begin(), cands.end(),
                  [](const std::pair<long long, Component*>& a, const std::pair<long long, Component*>& b) {
                      if (a.first != b.first) return a.first < b.first;
                      return a.second->index < b.second->index;
                  });

        // ---- 貪婪挑出 independent set（彼此不共用 net）----
        ++stamp;
        setCells.clear();
        for (const auto& pc : cands) {
            if (static_cast<int>(setCells.size()) >= ismMaxSetSize_) break;
            Component* c = pc.second;
            bool conflict = false;
            for (int netIdx : db_.compIdx2NetIdx[c->index]) {
                if (netStamp[netIdx] == stamp) { conflict = true; break; }
            }
            if (conflict) continue;
            for (int netIdx : db_.compIdx2NetIdx[c->index]) netStamp[netIdx] = stamp;
            setCells.push_back(c);
        }
        for (Component* c : setCells) visited[c->index] = 1;
        visited[seed->index] = 1;
        const int n = static_cast<int>(setCells.size());
        if (n < 3) continue;
        ++numSets;
        sumSetSize += n;

        // ---- 額外的空位（可選）：視窗內放得下寬度 w、彼此不重疊的空位 ----
        slots.clear();
        if (ismMaxSlots_ > 0) {
            slotCands.clear();
            for (int r = std::max(0, r0 - ismRowRange_);
                 r <= std::min(static_cast<int>(db_.rows.size()) - 1, r0 + ismRowRange_); ++r) {
                for (SegIndex* si : segsByRow[r]) {
                    if (si->seg->xh < seed->x - xHalf || si->seg->xl > seed->x + xHalf) continue;
                    const int sw = si->siteWidth;
                    const int need = (w + sw - 1) / sw;
                    const auto& fs = si->freeSites;
                    size_t k = static_cast<size_t>(std::lower_bound(fs.begin(), fs.end(), seed->x - xHalf) - fs.begin());
                    while (k < fs.size() && fs[k] <= seed->x + xHalf) {
                        // 找出從 fs[k] 開始的連續空 site 長度
                        size_t e = k;
                        while (e + 1 < fs.size() && fs[e + 1] == fs[e] + sw) ++e;
                        const int runLen = static_cast<int>(e - k + 1);
                        for (int t = 0; t + need <= runLen; t += need) {   // 切成互不重疊的 slot
                            const int sx = fs[k + t];
                            if (sx > seed->x + xHalf) break;
                            const int sy = si->seg->row->y0;
                            if (overlapsFixedBlock(sx, sx + w, sy, sy + std::max(1, seed->height_dbu))) continue;
                            const long long d = std::llabs(static_cast<long long>(sx) - seed->x) +
                                                std::llabs(static_cast<long long>(sy) - seed->y);
                            slotCands.push_back(std::make_pair(d, IsmTarget{sx, sy, si}));
                        }
                        k = e + 1;
                    }
                }
            }
            std::sort(slotCands.begin(), slotCands.end(),
                      [](const std::pair<long long, IsmTarget>& a, const std::pair<long long, IsmTarget>& b) {
                          if (a.first != b.first) return a.first < b.first;
                          if (a.second.y != b.second.y) return a.second.y < b.second.y;
                          return a.second.x < b.second.x;
                      });
            for (size_t k = 0; k < slotCands.size() && static_cast<int>(slots.size()) < ismMaxSlots_; ++k)
                slots.push_back(slotCands[k].second);
        }
        const int m = static_cast<int>(slots.size());
        const int N = n + m;   // 位置數 = n 個 cell 位置 + m 個空位；列數補 m 個虛擬 cell（成本 0）

        // ---- benefit 矩陣：cell i 放到位置 j（j < n：cell j 的位置；j >= n：空位）----
        cost.assign(static_cast<size_t>(N) * N, 0);
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < N; ++j) {
                if (i == j) continue;
                const int tx = (j < n) ? setCells[j]->x : slots[j - n].x;
                const int ty = (j < n) ? setCells[j]->y : slots[j - n].y;
                cost[i * N + j] = -calBenefit(*setCells[i], tx, ty);
            }
        }
        const std::vector<int> assignAll = hungarianMin(cost, N);
        long long predicted = 0;
        bool identity = true, usesSlot = false;
        for (int i = 0; i < n; ++i) {
            predicted -= cost[i * N + assignAll[i]];
            if (assignAll[i] != i) identity = false;
            if (assignAll[i] >= n) usesSlot = true;
        }
        if (identity || predicted <= 0) continue;
        std::vector<int> assign(assignAll.begin(), assignAll.begin() + n);

        // ---- 套用並用實際 HPWL 驗證 ----
        affectedNets.clear();
        for (Component* c : setCells) {
            const auto& nl = db_.compIdx2NetIdx[c->index];
            affectedNets.insert(affectedNets.end(), nl.begin(), nl.end());
        }
        std::sort(affectedNets.begin(), affectedNets.end());
        affectedNets.erase(std::unique(affectedNets.begin(), affectedNets.end()), affectedNets.end());
        auto sumHPWL = [&]() {
            long long t = 0;
            for (int netIdx : affectedNets) {
                const NetBoundary& nb = db_.netsBoundingBoxs[netIdx];
                t += static_cast<long long>(nb.xmax - nb.xmin) + static_cast<long long>(nb.ymax - nb.ymin);
            }
            return t;
        };
        const long long before = sumHPWL();
        // 記下每顆 cell 的原位置（還原用）與目標位置
        std::vector<IsmTarget> origin(n), target(n);
        bool locOk = true;
        for (int i = 0; i < n; ++i) {
            auto it = comp_locs_.find(setCells[i]);
            if (it == comp_locs_.end()) { locOk = false; break; }
            origin[i] = IsmTarget{ setCells[i]->x, setCells[i]->y, it->second.seg };
        }
        if (!locOk) continue;
        for (int i = 0; i < n; ++i) target[i] = (assign[i] < n) ? origin[assign[i]] : slots[assign[i] - n];
        if (usesSlot) {
            if (!moveCellsToTargets(setCells, target)) continue;
        } else {
            if (!permuteSameWidthCells(setCells, assign)) continue;
        }
        recomputeNetBoundaries(affectedNets);
        const long long after = sumHPWL();

        if (after < before) {
            improved = true;
            ++numImproved;
            totalGain += before - after;
            for (Component* c : setCells) compORs[c->index] = findOptimalRegion(*c);
        } else {
            // 還原：每顆 cell 搬回原位置
            moveCellsToTargets(setCells, origin);
            recomputeNetBoundaries(affectedNets);
            ++numReverted;
        }
    }

    std::cout << "[ISM] sets " << numSets << " (avg size " << (numSets ? sumSetSize / numSets : 0)
              << "), improved " << numImproved
              << ", reverted " << numReverted << ", HPWL gain " << totalGain << std::endl;
    return improved;
}

// 通用搬移：先把所有要移動的 cell 從原位置移除（歸還 freeSites、移出 bin 與 segment），
// 再逐一放到目標位置（佔用 freeSites、放進 bin 與 segment）。目標可以是其他 cell 讓出的位置或空位。
bool GlobalSwap::moveCellsToTargets(const std::vector<Component*>& cells,
                                    const std::vector<IsmTarget>& targets) {
    const size_t n = cells.size();
    std::vector<char> moving(n, 0);
    for (size_t i = 0; i < n; ++i)
        moving[i] = (cells[i]->x != targets[i].x || cells[i]->y != targets[i].y);

    // 階段 1：移除
    for (size_t i = 0; i < n; ++i) {
        if (!moving[i]) continue;
        Component* c = cells[i];
        auto it = comp_locs_.find(c);
        if (it == comp_locs_.end() || !it->second.seg) return false;
        SegIndex* si = it->second.seg;
        removeComponentFromBin(*si, c, it->second.binId);
        RowSegment* rs = const_cast<RowSegment*>(si->seg);
        eraseComponentPtr(rs->components, c);
        const int need = (c->width_dbu + si->siteWidth - 1) / si->siteWidth;
        insertSites(si->freeSites, c->x, si->siteWidth, need);
        row_states_[rs->row].dirty = true;
    }
    // 階段 2：放到目標
    bool ok = true;
    for (size_t i = 0; i < n; ++i) {
        if (!moving[i]) continue;
        Component* c = cells[i];
        const IsmTarget& T = targets[i];
        SegIndex* si = T.si;
        const int need = (c->width_dbu + si->siteWidth - 1) / si->siteWidth;
        if (!eraseSites(si->freeSites, T.x, si->siteWidth, need)) ok = false;   // 理論上不會發生
        c->x = T.x;
        c->y = T.y;
        RowSegment* rs = const_cast<RowSegment*>(si->seg);
        c->orient = rs->row->orient;
        const int b = si->binOf(c->x);
        insertComponentPtrSorted(si->bins[b], c);
        insertComponentPtrSorted(rs->components, c);
        comp_locs_[c] = CompLoc{ si, b };
        row_states_[rs->row].dirty = true;
    }
    if (!ok) std::cout << "[ISM] warning: target sites were not free" << std::endl;
    return true;
}
