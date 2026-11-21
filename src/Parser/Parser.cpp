#include "Parser.hpp"
#include <iostream>
#include <fstream>
#include <sstream>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <cstdlib>     // atoi, atof
#include <unistd.h>    // access()
#include <limits>
#include <limits.h>  


bool Parser::parse(const ArgumentParser& argParser,
                   PlacementDB& db) {

    if(!parseLEF(argParser.inputLefFile, db)) return false;
    if(!parseDEF(argParser.inputDefFile, db)) return false;
    db.filep = argParser.exeFile;

    // 單位對齊（把 LEF 尺寸轉到 DEF 的 DBU）
    if (db.lef_dbu_per_micron > 0 && db.def_dbu_per_micron > 0 &&
        db.lef_dbu_per_micron != db.def_dbu_per_micron) {
        const double sc = double(db.def_dbu_per_micron) / double(db.lef_dbu_per_micron);
        for (auto& kv : db.sites) {
            kv.second.width_dbu  = int(kv.second.width_dbu  * sc + 0.5);
            kv.second.height_dbu = int(kv.second.height_dbu * sc + 0.5);
        }
        for (auto& kv : db.macros) {
            kv.second.width_dbu  = int(kv.second.width_dbu  * sc + 0.5);
            kv.second.height_dbu = int(kv.second.height_dbu * sc + 0.5);
        }
        db.lef_dbu_per_micron = db.def_dbu_per_micron;
    }

    // 預先存好每個 component 的 macro 寬高（已換算成 DEF DBU）
    for (Component& c : db.components) {
        const Macro* m = db.findMacro(c.macroName);
        c.hasMacro = (m != NULL);
        c.width_dbu  = m ? m->width_dbu  : 0;
        c.height_dbu = m ? m->height_dbu : 0;
    }

    // sort rows by y0，由小到大；y0 相同則 x0 由小到大
    std::sort(db.rows.begin(), db.rows.end(),
              [](const Row& a, const Row& b) {
                  if (a.y0 != b.y0) return a.y0 < b.y0;
                  return a.x0 < b.x0;
              });

    // 建立 compIdx2NetIdx 方便查詢
    // 也建立 netsBoundingBoxs 方便找Optimal Region
    db.compIdx2NetIdx.assign(db.components.size(), {});
    db.netsBoundingBoxs.resize(db.nets.size(), NetBoundary());

    for (size_t netIdx = 0; netIdx < db.nets.size(); ++netIdx) {
        Net& net = db.nets[netIdx];

        int xmin = std::numeric_limits<int>::max(); int xmax = std::numeric_limits<int>::min();
        int ymin = std::numeric_limits<int>::max(); int ymax = std::numeric_limits<int>::min();
        int xmin2 = xmin, xmax2 = xmax;
        int ymin2 = ymin, ymax2 = ymax;
        int cntMinX = 0, cntMaxX = 0, cntMinY = 0, cntMaxY = 0;

        for (NetPoint& pt : net.points) {
            int x = 0, y = 0;
            if (pt.type == NetPoint::INST) {
                // 建立 compIdx2NetIdx
                auto it = db.componentByName.find(pt.name);
                if (it == db.componentByName.end()) continue;
                size_t compIdx = it->second - &db.components[0]; // 指標差即索引
                db.compIdx2NetIdx[compIdx].push_back(static_cast<int>(netIdx));
                pt.compIdx = static_cast<int>(compIdx);   // 存起來，之後直接用索引

                // 取得元件位置
                x = it->second->x;
                y = it->second->y;
            } else {    // 為 PIN
                auto it = db.pins.find(pt.name);
                if (it == db.pins.end()) continue;
                x = it->second.x;
                y = it->second.y;
                pt.pinValid = true;                       // 存起來，之後直接用座標
                pt.pinX = x;
                pt.pinY = y;
            }

            // 更新 netsBoundingBoxs
            // X
            if (x < xmin) { xmin2=xmin; xmin=x; cntMinX=1; }
            else if (x == xmin) { cntMinX++; }
            else if (x < xmin2) { xmin2=x; }
            if (x > xmax) { xmax2=xmax; xmax=x; cntMaxX=1; }
            else if (x == xmax) { cntMaxX++; }
            else if (x > xmax2) { xmax2=x; }

            // Y
            if (y < ymin) { ymin2=ymin; ymin=y; cntMinY=1; }
            else if (y == ymin) { cntMinY++; }
            else if (y < ymin2) { ymin2=y; }
            if (y > ymax) { ymax2=ymax; ymax=y; cntMaxY=1; }
            else if (y == ymax) { cntMaxY++; }
            else if (y > ymax2) { ymax2=y; }

            if (xmin2==std::numeric_limits<int>::max()) xmin2=xmin;
            if (xmax2==-std::numeric_limits<int>::max()) xmax2=xmax;
            if (ymin2==std::numeric_limits<int>::max()) ymin2=ymin;
            if (ymax2==-std::numeric_limits<int>::max()) ymax2=ymax;
            
            db.netsBoundingBoxs[netIdx] = NetBoundary{ xmin, xmax, ymin, ymax,
                                                      xmin2, xmax2, ymin2, ymax2,
                                                      cntMinX, cntMaxX, cntMinY, cntMaxY };
        }
    }

    std::cout <<"[Parser] LEF/DEF parsing completed.\n";
    return true;
}

// 在特殊符號前後加空白，為了後續切 token
std::string Parser::normalizeLine(const std::string& s) {
    std::string out; 
    out.reserve(s.size() * 2);
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '(' || c == ')' || c == ';') { out.push_back(' '); out.push_back(c); out.push_back(' '); }
        else out.push_back(c);
    }
    return out;
}

// 以空白切 token
void Parser::splitTokens(const std::string& s, std::vector<std::string>& out) {
    out.clear();
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) out.push_back(tok);
}

int    Parser::toInt(const std::string& s)    { return std::atoi(s.c_str()); }
double Parser::toDouble(const std::string& s) { return std::atof(s.c_str()); }

// ---------------- LEF ----------------
bool Parser::parseLEF(const std::string& lefPath, PlacementDB& db) {
    std::ifstream fin(lefPath);
    if (!fin.is_open()) {
        std::cerr << "[Parser] Cannot open LEF input file: " << lefPath << "\n";
        return false;
    }

    std::string line;
    // inUNITS = 是否在 UNITS 區塊內, inSITE = 是否在 SITE 區塊內, inMACRO = 是否在 MACRO 區塊內
    bool inUNITS=false, inSITE=false, inMACRO=false;
    std::string curSiteName;
    Macro curMacro;

    while (std::getline(fin, line)) {
        const std::string norm = normalizeLine(line);
        std::vector<std::string> t; // tokens
        splitTokens(norm, t);
        if (t.empty()) continue;


        if (t[0] == "UNITS") { inUNITS = true; continue; }
        if (inUNITS) {
            if (t.size() >= 4 && t[0] == "DATABASE" && t[1] == "MICRONS")
                db.lef_dbu_per_micron = toInt(t[2]);
            if (std::find(t.begin(), t.end(), "END") != t.end()) inUNITS = false;   // 有 END 就離開 UNITS 區塊
            continue;
        }

        if (!inMACRO && t[0] == "SITE" && t.size() >= 2) { inSITE = true; curSiteName = t[1]; db.sites[curSiteName] = SiteInfo(); continue; }
        if (inSITE) {
            if (t.size() >= 4 && t[0] == "SIZE" && t[2] == "BY") {
                double w_um = toDouble(t[1]), h_um = toDouble(t[3]);
                db.sites[curSiteName].width_dbu  = int(w_um * db.lef_dbu_per_micron + 0.5);
                db.sites[curSiteName].height_dbu = int(h_um * db.lef_dbu_per_micron + 0.5);
            }
            if (t[0] == "END") { inSITE = false; continue; }
        }

        if (t[0] == "MACRO" && t.size() >= 2) { inMACRO = true; curMacro = Macro(); curMacro.name = t[1]; continue; }
        if (inMACRO) {
            if (t.size() >= 2 && t[0] == "CLASS") {
                curMacro.klass = t[1]; 
                // Remove ";" at the end if exists
                if (!curMacro.klass.empty() && curMacro.klass.back() == ';') curMacro.klass.pop_back();
            }
            if (t.size() >= 4 && t[0] == "SIZE" && t[2] == "BY") {
                double w_um = toDouble(t[1]), h_um = toDouble(t[3]);
                curMacro.width_dbu  = int(w_um * db.lef_dbu_per_micron + 0.5);
                curMacro.height_dbu = int(h_um * db.lef_dbu_per_micron + 0.5);
            }
            if (t[0] == "END") { db.macros[curMacro.name] = curMacro; inMACRO = false; }
        }
    }
    return true;
}

// ---------------- DEF ----------------
bool Parser::parseDEF(const std::string& defPath, PlacementDB& db) {
    std::ifstream fin(defPath);
    if (!fin.is_open()) {
        std::cerr << "[Parser] Cannot open DEF input file: " << defPath << "\n";
        return false;
    }

    std::string line;
    bool inCOMP=false, inPINS=false, inNETS=false;
    size_t expectPins = 0, expectNets = 0, expectComps = 0;

    while (std::getline(fin, line)) {
        const std::string norm = normalizeLine(line);
        std::vector<std::string> t; 
        splitTokens(norm, t);
        if (t.empty()) continue;

        if (t[0] == "UNITS") {
            if (t.size() >= 4 && t[1] == "DISTANCE" && t[2] == "MICRONS") {
                db.def_dbu_per_micron = toInt(t[3]);
            }
            continue;
        }

        if (t[0] == "DIEAREA" && t.size() >= 9) {
            db.die.xl = toInt(t[2]);  db.die.yl = toInt(t[3]);
            db.die.xh = toInt(t[6]);  db.die.yh = toInt(t[7]);
            continue;
        }

        if (t[0] == "ROW" && t.size() >= 10) {
            Row r;
            r.name = t[1]; r.siteName = t[2];
            r.x0 = toInt(t[3]); r.y0 = toInt(t[4]);
            r.orient = t[5];
            r.numSites = toInt(t[7]);
            r.stepX = toInt(t[11]); r.stepY = toInt(t[12]);
            db.rows.push_back(r);
            continue;
        }

        if (t[0] == "PINS" && t.size() >= 2) { //db.pins.max_load_factor(0.7f);
            inPINS = true; expectPins = toInt(t[1]); db.pins.reserve(expectPins); continue; }
        if (inPINS) {
            if (t[0] == "-" && t.size() >= 2) {
                Pin p; 
                p.name = t[1];
                std::string acc = norm;
                while (acc.find(';') == std::string::npos && std::getline(fin, line))
                    acc += " " + normalizeLine(line);

                std::vector<std::string> tt; 
                splitTokens(acc, tt);
                for (size_t i = 0; i + 1 < tt.size(); i++)
                    if (tt[i] == "NET") { p.net = tt[i+1]; break; }

                for (size_t i = 0; i + 4 < tt.size(); i++)
                    if ((tt[i] == "FIXED" || tt[i] == "PLACED")) {
                        p.x = toInt(tt[i+2]); p.y = toInt(tt[i+3]); break;
                    }

                db.pins[p.name] = p;
                continue;
            }
            if (t[0] == "END") { inPINS = false; continue; }
        }

        if (t[0] == "COMPONENTS" && t.size() >= 2) { 
            inCOMP = true; expectComps = toInt(t[1]); db.componentByName.reserve(expectComps); continue; }
        if (inCOMP) {
            if (t[0] == "-" && t.size() >= 3) {
                Component c; c.instName = t[1]; c.macroName = t[2];
                std::string acc = norm;
                while (acc.find(';') == std::string::npos && std::getline(fin, line))
                    acc += " " + normalizeLine(line);

                std::vector<std::string> tt; 
                splitTokens(acc, tt);
                for (size_t i = 0; i + 6 < tt.size(); ++i)
                    if ((tt[i] == "PLACED" || tt[i] == "FIXED" || tt[i] == "COVER")) {
                        c.x = toInt(tt[i+2]); c.y = toInt(tt[i+3]);
                        c.orient = tt[i+5];
                        c.fixed = (tt[i] != "PLACED");
                        break;
                    }
                c.index = db.components.size();
                db.components.push_back(c);
                continue;
            }
            if (t[0] == "END") { 
                inCOMP = false; 
                // 建立 componentByName 
                db.componentByName.clear();
                db.componentByName.reserve(db.components.size() * 2);
                for (auto& c : db.components)
                    db.componentByName[c.instName] = &c;
                continue;
            }
        }

        if (t[0] == "NETS" && t.size() >= 2) { inNETS = true; expectNets = toInt(t[1]); db.nets.reserve(expectNets); continue; }
        if (inNETS) {
            if (t[0] == "-" && t.size() >= 2) {
                Net net; net.name = t[1];
                std::string acc = norm;
                while (acc.find(';') == std::string::npos && std::getline(fin, line))
                    acc += " " + normalizeLine(line);

                std::vector<std::string> tt; 
                splitTokens(acc, tt);
                for (size_t i = 0; i < tt.size(); i++)
                    if (tt[i] == "(" && i + 3 < tt.size()) {
                        if (tt[i+1] == "PIN") {
                            NetPoint np; np.type = NetPoint::TOPPIN; np.name = tt[i+2];
                            net.points.push_back(np);
                        } else {
                            NetPoint np; np.type = NetPoint::INST; np.name = tt[i+1];
                            net.points.push_back(np);
                        }
                    }
                db.nets.push_back(net);
                continue;
            }
            if (t[0] == "END") { inNETS = false; continue; }
        }
    }
    
    return true;
}


