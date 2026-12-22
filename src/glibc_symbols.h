#pragma once

#include "target.h"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

struct GlibcLibrary {
    const char *name;
    unsigned sover;
    Version mergedIn;
};

struct GlibcAbilists {
    std::vector<std::string> libraries;
    std::vector<Version> versions;
    std::vector<std::string> targets;
    std::string contents;
    size_t inclusionsOffset = 0;
};

struct GlibcSymbol {
    unsigned library = 0;
    std::string name;
    bool isObject = false;
    std::map<unsigned, unsigned> sizes;
    bool hidden = false;
};

struct GlibcChange {
    enum Kind { Moved, Hidden, Removed };
    Kind kind;
    unsigned library;
    std::string symbol;
    Version since;
    unsigned from = 0;
    std::string target;
};

extern const std::vector<GlibcLibrary> glibcLibraries;

bool isGlibcLibraryMerged(const GlibcLibrary &library, const Version &version);
int compareVersions(const Version &a, const Version &b);
std::string versionText(const Version &version, char separator);

bool readGlibcAbilists(std::string contents, GlibcAbilists &abilists, std::string &error);
bool readGlibcChanges(const std::string &contents, const GlibcAbilists &abilists, std::vector<GlibcChange> &changes, std::string &error);
std::string writeGlibcChange(const GlibcAbilists &abilists, const GlibcChange &change);
bool listGlibcSymbols(const GlibcAbilists &abilists, size_t target, unsigned version, std::vector<GlibcSymbol> &symbols, std::string &error);
void applyGlibcChanges(const GlibcAbilists &abilists, const std::vector<GlibcChange> &changes, size_t target, unsigned version, std::vector<GlibcSymbol> &symbols);
