#include "Parser/ArgumentParser.hpp"
#include "Parser/Parser.hpp"
#include "OutputWriter/OutputWriter.hpp"
#include "Placer/SingleRowDP.hpp"
#include "Placer/GlobalSwap.hpp"
#include "Timer/Timer.hpp"

#include <iostream>
#include <random>
using namespace std;

long long totalHPWL(const PlacementDB& db, const std::vector<Net>& nets) {
    long long total = 0;
    for (size_t i = 0; i < nets.size(); ++i) {
        const NetBoundary& nb = db.netsBoundingBoxs[i];
        total += static_cast<long long>(nb.xmax - nb.xmin) +
                 static_cast<long long>(nb.ymax - nb.ymin);
    }
    return total;
}


int main(int argc, char *argv[]) {
    ArgumentParser argParser;
    if (!argParser.argparse(argc, argv)) {
        return 1;
    }
    Timer timer(argParser.timeLimitSec);
    timer.startTotalTimer();
    
    cout << "Input LEF File: " << argParser.inputLefFile << "\n";
    cout << "Input DEF File: " << argParser.inputDefFile << "\n";
    cout << "Output DEF File: " << argParser.outputDefFile << "\n";

    PlacementDB db;
    if (!Parser::parse(argParser, db)) {
        std::cerr << "Parsing LEF/DEF files failed!\n";
        return 1;
    }

    // Print component and net information
    std::cout << "[Main] Parsed " << db.macros.size() << " macros.\n";
    std::cout << "[Main] Parsed " << db.components.size() << " components.\n";
    std::cout << "[Main] Parsed " << db.nets.size() << " nets.\n";
    std::cout << "[Main] Parsed " << db.rows.size() << " rows.\n";
    std::cout << "[Main] Parse done at " << timer.totalElapsedSec() << "s\n";

    // single row clustered DP placer
    SingleRowDP placer(db);
    placer.run();
    std::cout << "[Main] SingleRowDP done at " << timer.totalElapsedSec() << "s\n";

    // 時間預算：deadline 之後還要寫 DEF + 釋放記憶體，實測約為讀檔時間的 0.15 倍以內
    //（public4：讀檔 16s，deadline 後約 2.4s 結束），保留 0.3 倍讀檔時間 + 5% 安全邊際
    const double parseSec = timer.totalElapsedSec();
    const double deadlineSec = argParser.timeLimitSec * 0.95 - 0.3 * parseSec;
    std::cout << "[Main] Time limit " << argParser.timeLimitSec << "s, parse+init "
              << parseSec << "s, optimization deadline at " << deadlineSec << "s\n";

    GlobalSwap placer2(db, &timer, deadlineSec);
    placer2.run();

    if (!OutputWriter::write(argParser.inputDefFile, argParser.outputDefFile, db)) {
        std::cerr << "Writing output DEF file failed!\n";
        return 1;
    }

    //long long hpwl = totalHPWL(db, db.nets);
    //std::cout << "[Main] Total HPWL: " << hpwl << "\n";
    
    timer.stopTotalTimer();
    timer.printTotal();
    return 0;
} 