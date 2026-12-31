#pragma once
#include <algorithm>
#include <array>
#include <optional>
#include <string_view>

namespace roller {
using Legacy = std::array<int,4>;
struct LegacyName { int id; std::string_view name; };
inline constexpr LegacyName knownLegacy[]={
    {9,"Ruby"},{10,"Sapphire"},{14,"Topaz"},{3,"Bismuth"},{5,"Gold"},{13,"Sulphur"},
    {7,"Jade"},{1,"Amethyst"},{2,"Basalt"},{4,"Diamond"},{6,"Granite"},{8,"Quicksilver"},
    {11,"Silver"},{12,"Stibnite"}};
constexpr std::string_view nameOf(int id) {
    for (auto entry:knownLegacy) if (entry.id==id) return entry.name;
    return {};
}
struct Group {
    Legacy ids;
    int duplicates;
    constexpr bool operator==(const Group&) const=default;
};
constexpr std::optional<Group> groupOf(Legacy values) {
    for (int id:values) if (id<0 || id>65535) return std::nullopt;
    std::sort(values.begin(),values.end());
    const auto end=std::unique(values.begin(),values.end());
    const int duplicates=int(values.end()-end);
    std::fill(end,values.end(),-1);
    return Group{values,duplicates};
}
struct Mageblood {
    Group group;
    int effect;
    constexpr bool operator==(const Mageblood&) const=default;
};
constexpr std::optional<Mageblood> makeMageblood(Legacy raw,int effect) {
    if (auto group=groupOf(raw)) return Mageblood{*group,effect};
    return std::nullopt;
}
}
