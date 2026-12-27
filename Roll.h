#pragma once
#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace roller {
using Legacy = std::array<int,4>;
enum Result { Unknown, Keep, Roll };
enum Source { Bag, Stash, Both };
struct LegacyName { int id; std::string_view name; };
inline constexpr LegacyName knownLegacy[]={
    {9,"Ruby"},{10,"Sapphire"},{14,"Topaz"},{3,"Bismuth"},{5,"Gold"},{13,"Sulphur"},
    {7,"Jade"},{1,"Amethyst"},{2,"Basalt"},{4,"Diamond"},{6,"Granite"},{8,"Quicksilver"},
    {11,"Silver"},{12,"Stibnite"}};
constexpr std::string_view nameOf(int id) {
    for (auto entry:knownLegacy) if (entry.id==id) return entry.name;
    return {};
}
constexpr Legacy combination(const Legacy& values) {
    auto result=values;
    std::sort(result.begin(),result.end());
    return result;
}
struct Group {
    Legacy ids;
    int duplicates;
    constexpr bool operator==(const Group&) const=default;
};
constexpr std::optional<Group> groupOf(Legacy values) {
    for (int id:values) if (id<0 || id>65535) return std::nullopt;
    values=combination(values);
    const auto end=std::unique(values.begin(),values.end());
    const int duplicates=int(values.end()-end);
    std::fill(end,values.end(),-1);
    return Group{values,duplicates};
}
struct Combo {
    std::array<int,4> ids{-1,-1,-1,-1};
    int size=0;
    constexpr bool valid() const {
        if (size<2 || size>4) return false;
        for (int i=0;i<size;++i) if (ids[i]<0) return false;
        return true;
    }
    constexpr bool operator==(const Combo&) const=default;
};
struct Rules {
    std::vector<int> excluded{9,10,14};
    std::vector<Combo> combinations;
    std::vector<Group> groups;
    constexpr bool isExcluded(int id) const {
        return std::find(excluded.begin(),excluded.end(),id)!=excluded.end();
    }
    constexpr void toggle(int id) {
        auto it=std::find(excluded.begin(),excluded.end(),id);
        if (it==excluded.end()) excluded.push_back(id);
        else excluded.erase(it);
    }
    constexpr bool containsAll(const Legacy& values,const Combo& combo) const {
        if (!combo.valid()) return false;
        std::array<bool,4> used{};
        for (int i=0;i<combo.size;++i) {
            bool found=false;
            for (int j=0;j<4;++j)
                if (!used[j] && values[j]==combo.ids[i]) { used[j]=true; found=true; break; }
            if (!found) return false;
        }
        return true;
    }
    constexpr Result decide(const Legacy& values) const {
        if ((std::ranges::min)(values)<0) return Unknown;
        for (int id:excluded)
            if (std::find(values.begin(),values.end(),id)!=values.end()) return Roll;
        if (const auto group=groupOf(values))
            for (const auto& entry:groups) if (*group==entry) return Roll;
        for (auto& combo:combinations) if (containsAll(values,combo)) return Roll;
        return Keep;
    }
    constexpr bool addCombination(const std::vector<int>& input) {
        if (input.size()<2 || input.size()>4) return false;
        for (int id:input) if (id<0 || id>65535) return false;
        auto sorted=input;
        std::sort(sorted.begin(),sorted.end());
        Combo combo;
        combo.size=int(sorted.size());
        for (int i=0;i<combo.size;++i) combo.ids[i]=sorted[i];
        if (!combo.valid()) return false;
        if (std::find(combinations.begin(),combinations.end(),combo)!=combinations.end()) return false;
        combinations.push_back(combo);
        return true;
    }
    constexpr bool excludeGroup(const Legacy& values) {
        const auto group=groupOf(values);
        if (!group) return false;
        if (std::find(groups.begin(),groups.end(),*group)!=groups.end()) return false;
        groups.push_back(*group);
        return true;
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
    rules.toggle(9);
    rules.toggle(10);
    rules.toggle(14);
    if (rules.decide({10,3,14,13})!=Keep) return false;
    if (!rules.addCombination({13,13}) || rules.addCombination({13,13}) || rules.addCombination({5})) return false;
    if (rules.decide({5,13,13,3})!=Roll || rules.decide({3,13,13,5})!=Roll ||
        rules.decide({13,13,13,13})!=Roll || rules.decide({5,13,3,5})!=Keep) return false;
    if (!rules.addCombination({3,5,9,13}) || rules.decide({9,5,13,3})!=Roll ||
        rules.decide({9,5,13,14})!=Keep) return false;
    rules.toggle(9);
    return rules.decide({9,5,13,14})==Roll && rules.decide({3,5,13,14})==Keep;
}());
static_assert(groupOf({1,1,2,3})==groupOf({2,3,2,1}));
static_assert(groupOf({1,1,2,3})==groupOf({3,1,2,3}));
static_assert(groupOf({1,1,2,3})!=groupOf({1,1,2,4}));
static_assert(groupOf({1,2,3,4})==groupOf({4,2,1,3}));
static_assert(groupOf({1,1,1,2})==groupOf({1,2,2,1}));
static_assert(groupOf({1,1,1,1})->duplicates==3);
static_assert(!groupOf({1,1,2,-1}));
static_assert(groupOf({1,2,3,4})->duplicates==0 && groupOf({1,1,2,3})->duplicates==1 &&
              groupOf({1,1,2,2})->duplicates==2 && groupOf({1,1,1,2})->duplicates==2);
static_assert(!groupOf({1,2,3,65536}) && !groupOf({-2,1,2,3}));
static_assert([] {
    Rules rules;
    rules.excluded.clear();
    if (rules.decide({1,1,2,3})!=Keep || rules.decide({2,2,1,3})!=Keep) return false;
    if (!rules.excludeGroup({3,1,2,1})) return false;
    if (rules.excludeGroup({1,3,2,1}) || rules.excludeGroup({1,2,-1,3}) ||
        rules.excludeGroup({1,2,3,65536}) || rules.groups.size()!=1) return false;
    if (rules.decide({2,1,3,1})!=Roll || rules.decide({2,2,1,3})!=Roll) return false;
    if (rules.decide({1,1,2,4})!=Keep || rules.decide({1,2,3,4})!=Keep) return false;
    if (rules.decide({-1,1,2,3})!=Unknown) return false;
    if (!rules.excludeGroup({5,5,5,9})) return false;
    if (rules.decide({9,5,5,5})!=Roll || rules.decide({5,9,9,5})!=Roll) return false;
    if (rules.decide({5,5,5,5})!=Keep || rules.decide({5,9,9,10})!=Keep) return false;
    if (!rules.addCombination({100,200})) return false;
    if (rules.decide({400,300,200,100})!=Roll || rules.decide({300,400,500,600})!=Keep) return false;
    for (auto it=rules.groups.begin();it!=rules.groups.end();++it)
        if (it->duplicates==1) { rules.groups.erase(it); break; }
    if (rules.decide({2,1,3,1})!=Keep || rules.decide({9,5,5,5})!=Roll) return false;
    return rules.groups.size()==1 && rules.decide({300,400,500,600})==Keep;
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
