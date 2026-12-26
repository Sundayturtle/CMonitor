#include "common/StringUtils.hpp"

#include <windows.h>

#include <limits>

namespace cmonitor {

std::wstring utf8ToWide(std::string_view input) {
    if (input.empty()) {
        return {};
    }
    if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int srcLen = static_cast<int>(input.size());
    const int needed = MultiByteToWideChar(CP_UTF8, 0, input.data(), srcLen, nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), srcLen, result.data(), needed);
    return result;
}

std::string wideToUtf8(std::wstring_view input) {
    if (input.empty()) {
        return {};
    }
    if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int srcLen = static_cast<int>(input.size());
    const int needed = WideCharToMultiByte(CP_UTF8, 0, input.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), srcLen, result.data(), needed, nullptr, nullptr);
    return result;
}

std::wstring trim(std::wstring_view input) {
    auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };
    size_t start = 0;
    while (start < input.size() && isSpace(input[start])) {
        ++start;
    }
    size_t end = input.size();
    while (end > start && isSpace(input[end - 1])) {
        --end;
    }
    return std::wstring(input.substr(start, end - start));
}

std::wstring stripQuotes(std::wstring_view input) {
    std::wstring s = trim(input);
    while (s.size() >= 2 &&
           ((s.front() == L'"' && s.back() == L'"') ||
            (s.front() == L'\'' && s.back() == L'\''))) {
        s = trim(std::wstring_view(s).substr(1, s.size() - 2));
    }
    return s;
}

std::wstring toLower(std::wstring_view input) {
    if (input.empty()) {
        return {};
    }
    std::wstring result(input);
    if (result.size() <= static_cast<size_t>(std::numeric_limits<DWORD>::max())) {
        CharLowerBuffW(result.data(), static_cast<DWORD>(result.size()));
    }
    return result;
}

std::vector<std::wstring> splitCsv(std::wstring_view input) {
    std::vector<std::wstring> items;
    size_t start = 0;
    while (start <= input.size()) {
        const size_t comma = input.find(L',', start);
        const std::wstring_view part = (comma == std::wstring_view::npos)
            ? input.substr(start)
            : input.substr(start, comma - start);
        std::wstring cleaned = trim(part);
        if (!cleaned.empty()) {
            items.push_back(std::move(cleaned));
        }
        if (comma == std::wstring_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return items;
}

} // namespace cmonitor
