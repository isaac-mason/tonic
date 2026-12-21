#pragma once

#include <string>

#include "cache.h"

struct Sysroot;
struct Target;

bool muslStaticLibc(Cache &cache, const Sysroot &sysroot, const Target &target, const std::string &self,
                    int jobs, CacheEntry &entry, std::string &error);
