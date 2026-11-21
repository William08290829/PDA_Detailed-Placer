#pragma once
#include <string>
#include "../Structure/Structure.hpp"

// 不使用命名空間，直接沿用你目前的全域結構宣告

class OutputWriter {
public:
    // 依 inputDef 逐字讀入；僅在 COMPONENTS 區塊中，將每個元件的 (x,y,orient)
    // 依據 db.components 覆寫；其他所有區塊逐字原樣輸出到 outputDef
    // 回傳 true 表成功、false 表 I/O 或解析錯誤（檔案無法開啟等）
    static bool write(const std::string& inputDefPath,
                      const std::string& outputDefPath,
                      const PlacementDB& db);

private:
    // 判斷字串前綴（忽略前置空白）
    static bool isStartsWith(const std::string& s, const std::string& pfx);

    // 從一個完整的 component 敘述（可能跨行，直到 ';'）中抓出 instance 名稱
    static std::string extractInstanceName(const std::string& compStmt);

    // 在 component 敘述字串中，將 (x,y) 與 orient 替換掉。
    // - 若原本有 + (PLACED|FIXED|COVER) (...) ORIENT，僅替換數值與方向，保留原關鍵字
    // - 若沒有上述子句，則在 ';' 前插入 "+ PLACED ( x y ) ORIENT"
    static std::string rewriteXYOrient(const std::string& compStmt,
                                       int x, int y, const std::string& orient);
};
