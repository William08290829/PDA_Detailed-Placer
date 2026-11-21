#pragma once
#include <string>
#include <vector>
#include <map>
#include "../Structure/Structure.hpp"  
#include "ArgumentParser.hpp"

class Parser {
public:
    static bool parse(const ArgumentParser& argParser,
                      PlacementDB& db);

private:
    static bool parseLEF(const std::string& lefPath, PlacementDB& db);
    static bool parseDEF(const std::string& defPath, PlacementDB& db);


    static std::string normalizeLine(const std::string& s);
    static void splitTokens(const std::string& s, std::vector<std::string>& out);
    static int toInt(const std::string& s);
    static double toDouble(const std::string& s);
};

