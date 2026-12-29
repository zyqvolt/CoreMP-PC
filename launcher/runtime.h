#pragma once

#include <filesystem>

namespace saol {

std::filesystem::path appFolder();
std::filesystem::path fixedRuntime(const std::filesystem::path& app, bool progress);
bool needsFixedRuntime();
bool installEvergreen();

}
