#pragma once

#include "../Structure/Structure.hpp"
#include <unordered_map>
#include <vector>

class SingleRowDP {
public:
    explicit SingleRowDP(PlacementDB& db);
    void run();

private:
    PlacementDB& db_;
    std::unordered_map<int, const Row*> row_by_y_;  // y0 -> Row*

    // 所有 fixed macro 的矩形（已考慮方向），在 buildSegments 一開始只建一次，依 y0 排序；
    // 取代原本「每條 row 都掃過全部 component」的做法
    struct FixedRect { int x0, x1, y0, y1; };
    std::vector<FixedRect> fixedRects_;

    std::vector<RowSegment> buildSegments();
    void collectSegmentsForRow(const Row& row,
                               const std::vector<Component*>& fixed,
                               const std::vector<Component*>& movable,
                               std::vector<RowSegment>& out) const;
    void assignMovableToSegments(const Row& row,
                                 const std::vector<Component*>& movable,
                                 std::vector<RowSegment>& segments) const;
    // void placeSegment(RowSegment& segment) const;

    const Row* findRowForComponent(const Component& comp) const;
    int componentWidthDBU(const Component& comp) const;
    // int componentWidthSites(const Component& comp, int siteWidth) const;
    // int siteAlignedLeft(double value, int siteWidth, int minLeft, int maxLeft) const;
    // void updateClusterPlacement(Cluster& cluster, int segLeft, int segRight) const;
};
