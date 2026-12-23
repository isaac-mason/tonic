#pragma once

#include <string>
#include <vector>

#include "target.h"

std::vector<std::string> targetFlags(const Target &target, bool assembly);
