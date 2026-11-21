#pragma once
// Structure/Structure.hpp

#include <string>
#include <vector>
#include <unordered_map>
#include <utility>


struct SiteInfo {
    int width_dbu  = 0;   // site 寬 (DBU)
    int height_dbu = 0;   // site 高 (DBU)
};

struct Row {
    std::string name;
    std::string siteName;
    int x0 = 0, y0 = 0;   // row 起點 (DBU)
    std::string orient;   // "N" / "FS" 
    int numSites = 0;     // DO N BY 1
    int stepX = 0, stepY = 0; // STEP <sx> <sy> (DBU)
    // stepX: site 間隔 in x direction
};

struct Macro {
    std::string name;
    std::string klass;    // "CORE" or "BLOCK"
    int width_dbu  = 0;
    int height_dbu = 0;
};

struct Component {
    std::string instName;   // 實例名 (U1)
    std::string macroName;  // 類型名 (INVX1)
    int x = 0, y = 0;       // 位置 (DBU)
    std::string orient = "N";
    bool fixed = false;     // FIXED/COVER => true, PLACED => false

    // 由 Parser 在單位換算後填入，避免熱迴圈中用 macroName 字串查 macros
    bool hasMacro = false;
    int width_dbu = 0;      // macro 寬 (DBU)；找不到 macro 時為 0
    int height_dbu = 0;     // macro 高 (DBU)

    int index = -1;        // 在 PlacementDB.components 的索引
};

struct Pin {
    std::string name;   // I/O pin 名
    std::string net;    // 所屬 net
    int x = 0, y = 0;   // 固定座標 (DBU)
};

struct NetPoint {
    enum Type { INST, TOPPIN } type = INST; // cell 端 or TOP-level PIN
    std::string name;  // INST: instName；TOPPIN: pinName

    // 由 Parser 預先解析，避免熱迴圈中用 name 字串查 hash table
    int compIdx = -1;      // INST：在 PlacementDB.components 的索引；找不到為 -1
    bool pinValid = false; // TOPPIN：是否找得到此 pin
    int pinX = 0, pinY = 0;// TOPPIN：固定座標 (DBU)
};

struct Net {
    std::string name;
    std::vector<NetPoint> points;
};

struct DieArea {
    int xl = 0, yl = 0, xh = 0, yh = 0;
};

struct RowSegment {
    const Row* row = nullptr;
    int xl = 0;
    int xh = 0; // xh = high boundary 
    std::vector<Component*> components;
};

struct Cluster {
    int width_sites = 0;
    int site_width = 0;
    double weight_sum = 0.0;
    double target_sum = 0.0;
    int placed_x = 0;
    std::vector<Component*> components;
};

struct NetBoundary {
    int xmin = 0, xmax = 0, ymin = 0, ymax = 0;
    int xmin2 = 0, xmax2 = 0; // 第二小的 x 範圍
    int ymin2 = 0, ymax2 = 0; // 第二小的 y 範圍
    int cntMinX = 0, cntMaxX = 0;   // 計數最小/大 x 的 cell 數量
    int cntMinY = 0, cntMaxY = 0;

    NetBoundary() = default;
    NetBoundary(int xmi, int xma, int ymi, int yma,
                int xmi2, int xma2, int ymi2, int yma2,
                int cMinX, int cMaxX, int cMinY, int cMaxY)
        : xmin(xmi), xmax(xma), ymin(ymi), ymax(yma),
          xmin2(xmi2), xmax2(xma2), ymin2(ymi2), ymax2(yma2),
          cntMinX(cMinX), cntMaxX(cMaxX), cntMinY(cMinY), cntMaxY(cMaxY) {}
};

struct Region {
    int xl = 0, xh = 0, yl = 0, yh = 0;
    bool empty() const { return (xl > xh) || (yl > yh); }
    Region() = default;
    Region(int xlow, int xhigh, int ylow, int yhigh)
        : xl(xlow), xh(xhigh), yl(ylow), yh(yhigh) {}
};

struct PlacementDB {
    int lef_dbu_per_micron = 1;
    int def_dbu_per_micron = 1;

    std::unordered_map<std::string, SiteInfo> sites; // siteName -> SiteInfo
    DieArea die;

    std::unordered_map<std::string, Macro> macros;     // macroName -> Macro
    std::vector<Row> rows;
    std::vector<Component> components;
    std::unordered_map<std::string, Component*> componentByName; // instName -> Component*
    std::unordered_map<std::string, Pin> pins;         // pinName -> Pin
    std::vector<Net> nets;
    std::vector<std::vector<int>> compIdx2NetIdx; // component index -> list of net indices
    std::vector<NetBoundary> netsBoundingBoxs; // net index -> NetBoundary

    std::vector<RowSegment> rowSegments;

    // std::unordered_map<std::string, int> compName2Index; // instName -> index in components

    const Macro* findMacro(const std::string& name) const {
        auto it = macros.find(name);
        return (it == macros.end()) ? NULL : &it->second;
    }
    std::string filep;
};

// GlobalSwap.hpp
struct SegIndex {
    const RowSegment* seg;                // 指回既有 segment
    int siteWidth;                        // seg->row->stepX
    int binSites;                         // 每 bin 幾個 site，建議 8~32
    int numBins;                          // = ceil( (seg->xh - seg->xl) / (binSites*siteWidth) )
    std::vector<std::vector<Component*>> bins;  // bins[b] 裝這個 bin 的 cells
    std::vector<int> freeSites;          // 可用的空 sites

    int binOf(int x) const {    // 根據 x 計算落在哪個 bin
        const int L = seg->xl, R = seg->xh;
        if (x < L) x = L; else if (x >= R) x = R - 1;
        const int BW = binSites * siteWidth;
        int id = (x - L) / BW;
        if (id < 0) id = 0;
        if (id >= numBins) id = numBins - 1;
        return id;
    }
};

// 記住每顆 cell 目前在哪段哪個 bin
struct CompLoc { SegIndex* seg; int binId; };

// struct PlacedInst {
//     int x=0, y=0;
//     std::string orient="N";
//     bool fixed=false;
// };
// using PlacementMap = std::unordered_map<std::string, PlacedInst>;
