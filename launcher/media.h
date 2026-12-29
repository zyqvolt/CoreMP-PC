#pragma once

#include <windows.h>

#include <atomic>
#include <string>
#include <string_view>

namespace saol {

std::wstring serverLink(std::string_view value, bool discord = false);
std::string loadImage(const std::string& url, bool banner, const std::atomic_bool& cancel);

}
