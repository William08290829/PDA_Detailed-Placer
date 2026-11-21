#pragma once

#include "../Structure/Structure.hpp"
#include "../Timer/Timer.hpp"
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <utility>

class GlobalSwap {
public:
    // timer / deadlineSec：當 timer->totalElapsedSec() >= deadlineSec 時停止最佳化
    GlobalSwap(PlacementDB& db, const Timer* timer = nullptr, double deadlineSec = 1e18);
    void run();

    int rangeBins_ = 2; // 往左右各看幾個 bin

private:
    PlacementDB& db_;
    const Timer* timer_;
    double deadlineSec_;
    bool timeUp() const { return timer_ && timer_->totalElapsedSec() >= deadlineSec_; }
    std::vector<SegIndex> seg_indices_; // 所有 segment 的 bin index
    std::unordered_map<Component*, CompLoc> comp_locs_; // 每顆 cell的位置
    struct FixedBlock { int xl; int xh; int yl; int yh; };
    std::vector<FixedBlock> fixed_blocks_;
    std::vector<Region> compORs;    // compIdx -> optimal region

    struct RowState {
        std::vector<Component*> occupants;
        bool dirty = true;
    };
    std::unordered_map<const Row*, RowState> row_states_;

    struct MoveCandidate {
        const Row* row = nullptr;
        int x = 0;
        double delta = 0.0; // newHPWL - baseHPWL
        bool valid = false;
    };

    struct SlotCandidate {
        const SegIndex* seg = nullptr;
        int position = 0;   // DBU
        int index = 0;      // index within seg->freeSites

        SlotCandidate() = default;
        SlotCandidate(const SegIndex* s, int pos, int idx)
            : seg(s), position(pos), index(idx) {}
    };

    void buildBinIndex(const PlacementDB& db,
                       const std::vector<RowSegment>& segs,
                       int binSites,                        // 例如 16
                       std::vector<SegIndex>& out,
                       std::unordered_map<Component*, CompLoc>& compLoc);
    Region findOptimalRegion(const Component& comp) const;
    void gatherCandidates( const Component& comp, Region& OR,
                          std::vector<Component*>& cellOut,
                          std::vector<SlotCandidate>& slotOut) const;
    long long calBenefit(const Component& a, const Component& b) const;
    long long calBenefit(const Component& a, int newX, int newY) const;
    bool applySlotMove(Component& comp, const SlotCandidate& slot);
    bool applyCellSwap(Component& a, Component& b);
    void recomputeNetBoundaries(const std::vector<int>& netIndices);
    void recomputeNetBoundary(int netIdx);
    long long componentHPWL(const Component& comp) const;
    bool overlapsFixedBlock(int xl, int xh, int yl, int yh) const;
    std::pair<long long, long long> partialHPWL(const Component& a, const Component& b) const;
    std::pair<long long, long long> partialHPWL(const Component& a, int newX, int newY) const;

    bool VerticalSwap(Component& comp);

    bool LocalReordering();
    bool SegmentClustering();   // FastPlace-DP single-segment clustering（HPWL 導向）
    bool IndependentSetMatching();  // ISM：同寬度、彼此不共用 net 的 cell 一起求最佳排列（LAP）
    // 把一組同寬度 cell 依 assign[i] = j（cell i 搬到原本 cell j 的位置）重新排列
    bool permuteSameWidthCells(const std::vector<Component*>& cells, const std::vector<int>& assign);
    // 通用版：把每顆 cell 搬到指定的 (x, y, SegIndex)，目標可以是其他 cell 讓出的位置或空位
    struct IsmTarget { int x; int y; SegIndex* si; };
    bool moveCellsToTargets(const std::vector<Component*>& cells, const std::vector<IsmTarget>& targets);

    // 最終設定（組合 C）：Global Swap 用 first-improvement，並開啟 single-segment clustering。
    // 實驗（-t 70）顯示 best-improvement 在 public3/4 因每顆 cell 評估較久、少跑一輪而略差，
    // 程式碼保留，需要時把 useBestImprovement_ 改成 true 即可。
    bool useBestImprovement_ = false;
    bool useClustering_ = true;
    bool useISM_ = true;
    // ISM 參數
    int ismMaxSetSize_ = 64;      // 一組 independent set 最多幾顆 cell
    int ismRowRange_ = 2;         // 往上下各搜尋幾個 row
    int ismXHalfSites_ = 200;     // 往左右各搜尋幾個 site
    // 以下依 -t 70 的實驗結果決定：
    bool ismSkipSeedInOR_ = false;   // 種子已在自己的 optimal region 內就不當種子（實驗：無明顯效果）
    int ismMaxSlots_ = 16;           // 每組額外加入幾個空位當作可選位置（實驗：public3 約 +0.25%；16/32/64 差不多）
    std::string passOrder_ = "GLIC"; // 每輪步驟順序：G=GlobalSwap, L=LocalReordering, I=ISM, C=Clustering
                                     //（實驗：GLIC 在相同 CPU 時間下略優於 GILC/IGLC/GCIL，論文的 LIGLC 最差）
    std::pair<long long, std::vector<Component*>> enumeratePermutations(
            const RowSegment& seg,
            const std::vector<Component*>& batch) const;
            
    long long calBatchBenefit(const RowSegment& seg,
                              const std::vector<Component*>& batch,
                              int startX,
                              int endX) const;
    long long evaluatePermutation(const RowSegment& seg,
                                   const std::vector<Component*>& perm,
                                   int startX) const;
};
