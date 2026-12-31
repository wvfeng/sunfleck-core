#pragma once
#include <sunfleck/ui.h>
#include <array>
#include <string_view>

namespace culture {
// Keep the same civil date and decimal semantics on hosted and desktop
// backends. Do not change the process-wide C locale.
enum class Order { ymd, mdy, dmy };
struct Profile {
    const char* name;
    Order order;
    char separator, decimal;
    unsigned first;
    const char* pattern;
    std::array<const char*,7> days;
};
inline constexpr std::array<const char*,7> chinese{"日","一","二","三","四","五","六"};
inline constexpr std::array<const char*,7> english{"Su","Mo","Tu","We","Th","Fr","Sa"};
inline constexpr Profile profiles[] = {
    {"",Order::ymd,'-','.',1,"yyyy-MM-dd",chinese},
    {"zh-CN",Order::ymd,'/','.',1,"yyyy/MM/dd",chinese},
    {"en-US",Order::mdy,'/','.',0,"MM/dd/yyyy",english},
    {"en-GB",Order::dmy,'/','.',1,"dd/MM/yyyy",english},
    {"de-DE",Order::dmy,'.',',',1,"dd.MM.yyyy",{"So","Mo","Di","Mi","Do","Fr","Sa"}},
    {"fr-FR",Order::dmy,'/',',',1,"dd/MM/yyyy",{"Di","Lu","Ma","Me","Je","Ve","Sa"}},
    {"ja-JP",Order::ymd,'/','.',0,"yyyy/MM/dd",{"日","月","火","水","木","金","土"}}
};
inline const Profile* find(std::string_view name)
{
    auto fold = [](char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a'-'A') : int(ch); };
    for (const auto& profile : profiles) {
        const std::string_view key = profile.name;
        if (name.size() != key.size()) continue;
        size_t i = 0;
        while (i < key.size() && fold(name[i]) == fold(key[i])) ++i;
        if (i == key.size()) return &profile;
    }
    return nullptr;
}
const Profile& current(const ui_app* app);
const Profile& effective(const ui_node& node);
}
