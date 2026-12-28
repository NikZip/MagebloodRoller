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
struct GroupRule : Group { int through=50; };
struct Combo {
    int through=50;
    std::array<int,4> ids{-1,-1,-1,-1};
    int size=0;
    bool noDup=false;   // правило требует пояс без дублей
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
    std::vector<GroupRule> groups;
    constexpr bool isExcluded(int id) const {
        return std::find(excluded.begin(),excluded.end(),id)!=excluded.end();
    }
    constexpr void toggle(int id) {
        auto it=std::find(excluded.begin(),excluded.end(),id);
        if (it==excluded.end()) excluded.push_back(id);
        else excluded.erase(it);
    }
    constexpr bool containsAll(const Legacy& values,const Combo& combo,int duplicates) const {
        if (!combo.valid()) return false;
        if (combo.noDup && duplicates>0) return false;
        std::array<bool,4> used{};
        for (int i=0;i<combo.size;++i) {
            bool found=false;
            for (int j=0;j<4;++j)
                if (!used[j] && values[j]==combo.ids[i]) { used[j]=true; found=true; break; }
            if (!found) return false;
        }
        return true;
    }
    constexpr Result decide(const Legacy& values,int effect=-1) const {
        const auto group=groupOf(values);
        if (!group) return Unknown;
        for (int id:excluded)
            if (std::find(values.begin(),values.end(),id)!=values.end()) return Roll;
        int through=0;
        for (const auto& entry:groups) if (*group==entry) through=entry.through;
        for (const auto& combo:combinations) if (containsAll(values,combo,group->duplicates)) through=(std::max)(through,combo.through);
        if (!through) return Keep;
        if (through==50) return Roll;
        if (effect<25 || effect>50) return Unknown;
        return effect<=through?Roll:Keep;
    }
    constexpr bool addCombination(const std::vector<int>& input,int through=50,bool noDup=false) {
        if (through<25 || through>50) return false;
        if (input.size()<2 || input.size()>4) return false;
        for (int id:input) if (id<0 || id>65535) return false;
        auto sorted=input;
        std::sort(sorted.begin(),sorted.end());
        Combo combo;
        combo.size=int(sorted.size());
        for (int i=0;i<combo.size;++i) combo.ids[i]=sorted[i];
        if (!combo.valid()) return false;
        combo.noDup=noDup;
        for (const auto& rule:combinations) if (rule.ids==combo.ids && rule.size==combo.size && rule.noDup==combo.noDup) return false;
        combo.through=through;
        combinations.push_back(combo);
        return true;
    }
    constexpr bool excludeGroup(const Legacy& values,int through=50) {
        if (through<25 || through>50) return false;
        const auto group=groupOf(values);
        if (!group) return false;
        if (std::find(groups.begin(),groups.end(),*group)!=groups.end()) return false;
        groups.push_back({*group,through});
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
    int effect=-1;
    constexpr bool accept(unsigned long long scan,unsigned long long item,const Legacy& mods,
                          int count,int remaining,bool updated,int currentEffect=-1) {
        if (!scan || !item || !updated || count<=0 || remaining!=count-1 || (std::ranges::min)(mods)<0) {
            stamp=0;
            return false;
        }
        bool stable=stamp && stamp!=scan && address==item && values==mods && effect==currentEffect;
        effect=currentEffect;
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
static_assert([] {
    Rules rules;
    constexpr Legacy belt{11,5,11,8};
    if (!rules.excludeGroup(belt,31) || rules.decide(belt,31)!=Roll || rules.decide(belt,32)!=Keep ||
        rules.decide({5,5,8,11},32)!=Keep || rules.decide({8,8,5,11},25)!=Roll || rules.decide(belt)!=Unknown) return false;
    if (!rules.addCombination({11,5},35) || rules.decide(belt,35)!=Roll || rules.decide(belt,36)!=Keep ||
        rules.decide({11,5,8,9},50)!=Roll || rules.addCombination({5,11},30)) return false;
    RollReceipt receipt;
    return !receipt.accept(1,1,belt,2,1,true,31) && !receipt.accept(2,1,belt,2,1,true,32) && receipt.accept(3,1,belt,2,1,true,32);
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
// (k) noDup: {1,2} с noDup не покрывает пояс с дублями {1,1,2,3}, покрывает {1,2,3,4}.
static_assert([] {
    Rules rk;
    if (!rk.addCombination({1,2},30,true)) return false;
    if (!rk.combinations[0].noDup) return false;
    Legacy dupBelt{1,1,2,3}, plainBelt{1,2,3,4};
    if (rk.decide(dupBelt,30)!=Keep) return false;
    if (rk.decide(plainBelt,30)!=Roll) return false;
    if (!rk.addCombination({1,2},40)) return false;   // тот же состав без noDup — отдельное правило
    return rk.combinations.size()==2;
}());
}
