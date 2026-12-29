#pragma once

#include "query.h"

namespace saol {

std::vector<Server> parseServerList(std::string_view body);
#ifdef _WIN32
std::vector<Server> downloadServerList(const std::atomic_bool& cancel);
#endif

}
