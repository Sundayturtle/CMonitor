#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace cmonitor {

std::wstring utf8ToWide(std::string_view input);
std::string wideToUtf8(std::wstring_view input);
std::wstring trim(std::wstring_view input);
std::wstring stripQuotes(std::wstring_view input);
std::wstring toLower(std::wstring_view input);
std::vector<std::wstring> splitCsv(std::wstring_view input);

} // namespace cmonitor
