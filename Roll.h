#pragma once
#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

namespace roller {
using Legacy = std::array<int,4>;
enum Result { Unknown, Keep, Roll, Exception };
enum Source { Bag, Stash, Both };
struct LegacyName { int id; std::string_view name; };
inline constexpr LegacyName unwanted[]={{9,"Ruby"},{10,"Sapphire"},{14,"Topaz"}};
constexpr std::string_view nameOf(int id) {
    for (auto entry:unwanted) if (entry.id==id) return entry.name;
    switch (id) {
        case 3: return "Bismuth";
        case 5: return "Gold";
        case 13: return "Sulphur";
        default: return {};
    }
}
constexpr Legacy combination(Legacy values) {
    std::sort(values.begin(),values.end());
    return values;
}
struct Rules {
    std::vector<Legacy> exceptions;
    constexpr Result decide(const Legacy& values) const {
        if ((std::ranges::min)(values)<0) return Unknown;
        if (std::ranges::find(exceptions,combination(values))!=exceptions.end()) return Exception;
        for (auto entry:unwanted)
            if (std::ranges::find(values,entry.id)!=values.end()) return Roll;
        return Keep;
    }
    constexpr void allow(const Legacy& values) {
        if (decide(values)==Roll) exceptions.push_back(combination(values));
    }
};
constexpr int source(int mode,int bag,int stash,int spent,int limit) {
    if (limit<0 || (limit && spent>=limit)) return -1;
    if (mode!=Bag && stash>0) return Stash;
    if (mode!=Stash && bag>0) return Bag;
    return -1;
}
struct RollReceipt {
    unsigned long long stamp=0, address=0;
    Legacy values{};
    constexpr bool accept(unsigned long long scan,unsigned long long item,const Legacy& mods,
                          int count,int remaining,bool updated) {
        if (!scan || !item || !updated || count<=0 || remaining!=count-1 || (std::ranges::min)(mods)<0) {
            stamp=0;
            return false;
        }
        bool stable=stamp && stamp!=scan && address==item && values==mods;
        stamp=scan;
        address=item;
        values=mods;
        return stable;
    }
};
static_assert([] {
    Rules rules;
    if (rules.decide({10,3,14,13})!=Roll || rules.decide({5,9,10,3})!=Roll ||
        rules.decide({5,3,13,3})!=Keep || rules.decide({-1,9,10,14})!=Unknown) return false;
    rules.allow({9,5,5,3});
    rules.allow({5,9,3,5});
    return rules.exceptions.size()==1 && rules.decide({3,5,9,5})==Exception &&
        rules.decide({9,3,3,5})==Roll && rules.decide({5,3,10,5})==Roll && rules.decide({5,3,14,5})==Roll;
}());
static_assert(source(Bag,0,1,0,0)==-1 && source(Stash,1,2,0,1)==Stash);
static_assert(source(Both,1,1,1,0)==Stash && source(Both,1,0,1,0)==Bag && source(Both,0,1,1,0)==Stash);
static_assert(source(Both,1,1,2,2)==-1);
static_assert([] {
    RollReceipt receipt;
    constexpr Legacy bad{10,3,14,13}, good{5,3,13,3};
    return !receipt.accept(1,20,bad,3,3,true) && !receipt.accept(2,20,bad,3,2,false)
        && !receipt.accept(3,20,bad,3,2,true) && !receipt.accept(3,20,bad,3,2,true)
        && receipt.accept(4,20,bad,3,2,true) && source(Bag,2,0,1,0)==Bag
        && !receipt.accept(5,21,good,2,1,true) && receipt.accept(6,21,good,2,1,true);
}());
}
