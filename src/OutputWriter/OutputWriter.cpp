#include "OutputWriter.hpp"
#include <fstream>
#include <sstream>
#include <string>
#include <cctype>
#include <unordered_map>
#include <iostream>

bool OutputWriter::isStartsWith(const std::string& s, const std::string& pfx) {
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
    return s.compare(i, pfx.size(), pfx) == 0;
}

// 註：原本以 std::regex 實作，且 extractInstanceName 每次呼叫都重新編譯 regex，
//     在 90 萬個 component 的測資上寫檔要約 55 秒；改為手動字元掃描，輸出結果相同。
static inline bool isWs(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }
static inline bool isDig(char c) { return c >= '0' && c <= '9'; }

std::string OutputWriter::extractInstanceName(const std::string& compStmt) {
    // 形式："- <instName> <macroName> ..."（允許前置空白）
    size_t i = 0, n = compStmt.size();
    while (i < n && isWs(compStmt[i])) ++i;
    if (i >= n || compStmt[i] != '-') return std::string();
    ++i;
    while (i < n && isWs(compStmt[i])) ++i;
    size_t b = i;
    while (i < n && !isWs(compStmt[i])) ++i;
    return compStmt.substr(b, i - b);
}

// 嘗試從 pos（必須是 '+'）開始比對：
//   +\s*(PLACED|FIXED|COVER)\s*\(\s*-?\d+\s+-?\d+\s*\)\s*([A-Z]{1,2})
// 成功時回傳 true，並給出比對結尾 end 與模式 mode
static bool matchPlacedAt(const std::string& s, size_t pos, size_t& end, std::string& mode) {
    const size_t n = s.size();
    size_t i = pos + 1;
    while (i < n && isWs(s[i])) ++i;
    static const char* const kModes[] = {"PLACED", "FIXED", "COVER"};
    bool found = false;
    for (const char* k : kModes) {
        const size_t len = std::char_traits<char>::length(k);
        if (s.compare(i, len, k) == 0) { mode = k; i += len; found = true; break; }
    }
    if (!found) return false;
    while (i < n && isWs(s[i])) ++i;
    if (i >= n || s[i] != '(') return false;
    ++i;
    while (i < n && isWs(s[i])) ++i;
    for (int k = 0; k < 2; ++k) {          // 兩個整數
        if (i < n && s[i] == '-') ++i;
        if (i >= n || !isDig(s[i])) return false;
        while (i < n && isDig(s[i])) ++i;
        if (k == 0) {                       // 中間至少一個空白
            if (i >= n || !isWs(s[i])) return false;
            while (i < n && isWs(s[i])) ++i;
        }
    }
    while (i < n && isWs(s[i])) ++i;
    if (i >= n || s[i] != ')') return false;
    ++i;
    while (i < n && isWs(s[i])) ++i;
    if (i >= n || !(s[i] >= 'A' && s[i] <= 'Z')) return false;
    ++i;
    if (i < n && s[i] >= 'A' && s[i] <= 'Z') ++i;
    end = i;
    return true;
}

std::string OutputWriter::rewriteXYOrient(const std::string& compStmt,
                                          int x, int y, const std::string& orient)
{
    // 只更換第一個 "+ PLACED/FIXED/COVER ( oldX oldY ) oldORIENT" 的座標與方向，
    // 關鍵字 (PLACED/FIXED/COVER) 保留不變；component 敘述可能跨行。
    for (size_t p = compStmt.find('+'); p != std::string::npos; p = compStmt.find('+', p + 1)) {
        size_t end = 0;
        std::string mode;
        if (matchPlacedAt(compStmt, p, end, mode)) {
            std::ostringstream repl;
            repl << "+ " << mode << " ( " << x << " " << y << " ) " << orient;
            return compStmt.substr(0, p) + repl.str() + compStmt.substr(end);
        }
    }

    std::string out = compStmt;
    const auto semi = out.rfind(';');
    std::ostringstream ins;
    ins << " + PLACED ( " << x << " " << y << " ) " << orient << " ";
    if (semi != std::string::npos) {
        out.insert(semi, ins.str());
    } else {
        out.append(" ").append(ins.str()).append(";");
    }
    return out;
}

bool OutputWriter::write(const std::string& inputDefPath,
                         const std::string& outputDefPath,
                         const PlacementDB& db)
{
    std::ifstream fin(inputDefPath.c_str());
    if (!fin) {
        std::cerr << "[OutputWriter] Cannot open input DEF file: " << inputDefPath << "\n";
        return false;
    }

    std::ofstream fout(outputDefPath.c_str(), std::ios::trunc);
    if (!fout) {
        std::cerr << "[OutputWriter] Cannot open output DEF file: " << outputDefPath << "\n";
        return false;
    }


    std::string line;
    bool inComponents = false;

    // 是否正在累積一個跨行的 component 敘述
    bool accumulating = false;
    std::ostringstream compBuf;

    while (std::getline(fin, line)) {
        // 進入 COMPONENTS
        if (!inComponents && isStartsWith(line, "COMPONENTS")) {
            inComponents = true;
            fout << line << "\n";
            continue;
        }
        // 離開 COMPONENTS
        if (inComponents && isStartsWith(line, "END COMPONENTS")) {
            if (accumulating) {
                std::string stmt = compBuf.str();
                // 最後一個 component 還在緩衝：照樣處理
                const std::string inst = extractInstanceName(stmt);
                auto it = db.componentByName.find(inst);
                if (it != db.componentByName.end()) {
                    const Component* pc = it->second;
                    stmt = rewriteXYOrient(stmt, pc->x, pc->y, pc->orient);
                }
                fout << stmt << "\n";
                compBuf.str(""); compBuf.clear();
                accumulating = false;
            }
            inComponents = false;
            fout << line << "\n";
            continue;
        }

        if (!inComponents) {
            // 非 COMPONENTS 區塊全部輸出一樣的
            fout << line << "\n";
            continue;
        }

        // inComponents: 我們以「一個 component 敘述 = 從 '-' 開始直到 ';'」為單位處理
        if (!accumulating) {
            // 尚未累積：找是否是 component 起始
            if (isStartsWith(line, "-")) {
                compBuf.str(""); compBuf.clear();
                compBuf << line;
                if (line.find(';') != std::string::npos) {  // npos = 表示找不到的特別值
                    // 單行就結束
                    std::string stmt = compBuf.str();
                    const std::string inst = extractInstanceName(stmt);
                    auto it = db.componentByName.find(inst);
                    if (it != db.componentByName.end()) {
                        const Component* pc = it->second;
                        stmt = rewriteXYOrient(stmt, pc->x, pc->y, pc->orient);
                    }
                    fout << stmt << "\n";
                    compBuf.str(""); // 清空內容 
                    compBuf.clear(); // 清除狀態
                } else {
                    accumulating = true;
                }
            } else {
                // 不是元件起始（如空行/註解），原樣輸出
                fout << line << "\n";
            }
        } else {
            // 正在累積同一個 component 敘述
            compBuf << "\n" << line;
            if (line.find(';') != std::string::npos) {
                std::string stmt = compBuf.str();
                const std::string inst = extractInstanceName(stmt);
                auto it = db.componentByName.find(inst);
                if (it != db.componentByName.end()) {
                    const Component* cp = it->second;
                    stmt = rewriteXYOrient(stmt, cp->x, cp->y, cp->orient);
                }
                fout << stmt << "\n";
                compBuf.str(""); compBuf.clear();
                accumulating = false;
            }
        }
    }

    // 若檔尾仍在累積(有換行)
    if (accumulating) {
        std::string stmt = compBuf.str();
        const std::string inst = extractInstanceName(stmt);
        auto it = db.componentByName.find(inst);
        if (it != db.componentByName.end()) {
            const Component* cp = it->second;
            stmt = rewriteXYOrient(stmt, cp->x, cp->y, cp->orient);
        }
        fout << stmt << "\n";
    }

    std::cout << "[OutputWriter] Output DEF writing completed.\n";
    return fout.good(); // 代表「串流處於完全良好狀態」
}
