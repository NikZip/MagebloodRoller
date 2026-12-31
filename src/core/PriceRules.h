#pragma once
#include "core/Constants.h"
#include "core/Roll.h"
#include <optional>
#include <string_view>
#include <span>
#include <limits>

namespace pricing {
struct Filter {
    roller::Group group;
    int effectMin;
    int charmMin=1;
    bool exact=false;
    constexpr bool operator==(const Filter&) const = default;
};
constexpr std::optional<Filter> filterFor(const std::optional<roller::Mageblood>& belt,bool exact) {
    if (!belt) return std::nullopt;
    const int effect=belt->effect;
    if ((exact || belt->group.duplicates) && (effect<kv::kEffectMin || effect>kv::kEffectMax)) return std::nullopt;
    for (int id:belt->group.ids) if (id>=0 && roller::nameOf(id).empty()) return std::nullopt;
    return Filter{belt->group,exact?effect:belt->group.duplicates?effect-kv::kDupEffectOffset:0,1,exact};
}
constexpr std::optional<Filter> filterFor(const roller::Legacy& values,int effect,bool exact=false) {
    return filterFor(roller::makeMageblood(values,effect),exact);
}
struct Listing {
    roller::Legacy values;
    int effect, charms;
    std::string_view league, currency;
    double amount;
    bool active;
};
constexpr std::optional<double> lowest(const Filter& filter,std::string_view league,std::span<const Listing> listings) {
    std::optional<double> result;
    if (league.empty()) return result;
    for (const auto& item:listings) {
        if (!item.active || item.league!=league || item.currency!="divine" || item.charms<filter.charmMin ||
            !(item.amount>0 && item.amount<=(std::numeric_limits<double>::max)()) ||
            (filter.effectMin && (item.effect<filter.effectMin || item.effect>(filter.exact?filter.effectMin:kv::kEffectMax))) ||
            roller::groupOf(item.values)!=filter.group) continue;
        if (!result || item.amount<*result) result=item.amount;
    }
    return result;
}
static_assert([] {
    constexpr auto filter=filterFor({13,13,3,7},50);
    constexpr Listing offers[]={
        {{3,7,7,13},46,1,"L","divine",1,true}, {{3,7,7,13},50,0,"L","divine",2,true},
        {{3,5,5,13},50,1,"L","divine",3,true}, {{3,7,7,13},49,1,"L","chaos",4,true},
        {{3,7,7,13},48,2,"L","divine",12,true}, {{3,3,7,13},47,1,"L","divine",9,true}};
    return lowest(*filterFor({13,13,3,7},48,true),"L",offers)==12 && !lowest(*filterFor({13,13,3,7},50,true),"L",offers) &&
        filter && filter->effectMin==47 && filter==filterFor({3,3,13,7},50) &&
        filterFor({3,7,7,13},46)->effectMin==43 && filterFor({3,7,5,13},-1)->effectMin==0 &&
        !filterFor({3,7,7,13},-1) && lowest(*filter,"L",offers)==9 && !lowest(*filter,"other",offers);
}());
}
