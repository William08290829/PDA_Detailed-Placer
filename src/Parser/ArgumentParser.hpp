#pragma once    // 避免重複 include 相當於 #ifndef/#define/#endif。
#include <iostream>
#include <string>
#include <unistd.h>  // getopt
#include <cstdlib>   // atoi


// 用來解析 <net file> <cell file> <output file>
class ArgumentParser {
public:
    std::string inputLefFile, inputDefFile, outputDefFile, exeFile;
    int timeLimitSec = 300;   // -t <sec>：整體執行時間上限（預設 300 秒）

    bool argparse(int argc, char* argv[]) {
        int opt;
        // 允許"-h" 參數: 印出用法
        while ((opt = getopt(argc, argv, "ht:")) != -1) {
            switch (opt) {
                case 't':
                    timeLimitSec = std::atoi(optarg);
                    if (timeLimitSec <= 0) { printUsage(argv[0]); return false; }
                    break;
                case 'h':
                default:
                    printUsage(argv[0]);
                    return false;
            }
        }

        // 預期剩下 3 個位置參數
        // optind 是 getopt 的全域變數，指向"第一個非選項參數"的位置
        if (argc - optind != 3) {
            printUsage(argv[0]);
            return false;
        }
        
        exeFile = argv[0];
        inputLefFile = argv[optind];
        inputDefFile = argv[optind + 1];
        outputDefFile = argv[optind + 2];

        return true;
    }

    // 印出用法
    static void printUsage(const char* prog_name) {
        std::cerr << "Usage: " << prog_name << " [-t <time limit sec, default 300>] <input LEF> <input DEF> <output DEF>\n"
                  << "Example:\n"
                  << "    " << prog_name << " ../testcase/public1.lef ../testcase/public1.def ../output/public1.def\n";
    }
};
