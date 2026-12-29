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
// Одно правило на две роли: exact=true — «этот облик пояса рероллить до N%» (кнопка «Исключать» в рюкзаке),
// exact=false — «пояс содержит эти Legacy» (конструктор ручных правил, повторы id требуют нескольких слотов).
struct Rule {
    std::array<int,4> ids{-1,-1,-1,-1};
    int size=0;
    bool exact=false;
    bool noDup=false;   // осмысленно только при exact=false
    int through=50;
    constexpr bool valid() const {
        if (size<1 || size>4) return false;
        for (int i=0;i<size;++i) if (ids[i]<0 || ids[i]>65535) return false;
        if (exact) {
            if (noDup) return false;
            for (int i=1;i<size;++i) if (ids[i]==ids[i-1]) return false;
            return true;
        }
        return size>=2;
    }
    constexpr bool operator==(const Rule&) const=default;
};
struct RuleKey {
    std::array<int,4> ids{-1,-1,-1,-1};
    int size=0;
    bool exact=false;
    bool noDup=false;
    constexpr bool operator==(const RuleKey&) const=default;
};
constexpr RuleKey keyOf(const Rule& rule) { return {rule.ids,rule.size,rule.exact,rule.noDup}; }
// Сколько дублей у правила: у точного их ровно 4-size, у неточного — соседние повторы в списке id.
constexpr int duplicatesOf(const Rule& rule) {
    if (rule.exact) return 4-rule.size;
    int count=0;
    for (int i=1;i<rule.size;++i) if (rule.ids[i]==rule.ids[i-1]) ++count;
    return count;
}
struct Rules {
    std::vector<int> excluded{9,10,14};
    std::vector<Rule> rules;
    constexpr bool isExcluded(int id) const {
        return std::find(excluded.begin(),excluded.end(),id)!=excluded.end();
    }
    constexpr void toggle(int id) {
        auto it=std::find(excluded.begin(),excluded.end(),id);
        if (it==excluded.end()) excluded.push_back(id);
        else excluded.erase(it);
    }
    // Поштучное вложение id правила в слоты; duplicates — число дублей пояса для флага noDup.
    constexpr bool containsAll(const Legacy& values,int duplicates,const Rule& rule) const {
        if (!rule.valid() || rule.exact) return false;
        if (rule.noDup && duplicates>0) return false;
        std::array<bool,4> used{};
        for (int i=0;i<rule.size;++i) {
            bool found=false;
            for (int j=0;j<4;++j)
                if (!used[j] && values[j]==rule.ids[i]) { used[j]=true; found=true; break; }
            if (!found) return false;
        }
        return true;
    }
    constexpr bool matches(const Legacy& values,const Rule& rule) const {
        if (!rule.valid()) return false;
        const auto group=groupOf(values);
        if (!group) return false;
        if (rule.exact) {
            if (rule.size!=4-group->duplicates) return false;
            for (int i=0;i<rule.size;++i) {
                bool found=false;
                for (int j=0;j<rule.size;++j) if (group->ids[j]==rule.ids[i]) { found=true; break; }
                if (!found) return false;
            }
            return true;
        }
        return containsAll(values,group->duplicates,rule);
    }
    constexpr Result decide(const Legacy& values,int effect=-1) const {
        const auto group=groupOf(values);
        if (!group) return Unknown;
        for (int id:excluded)
            if (std::find(values.begin(),values.end(),id)!=values.end()) return Roll;
        int through=0;
        for (const auto& rule:rules) if (matches(values,rule)) through=(std::max)(through,rule.through);
        if (!through) return Keep;
        if (through==50) return Roll;
        if (effect<25 || effect>50) return Unknown;
        return effect<=through?Roll:Keep;
    }
    constexpr bool addRule(const std::vector<int>& input,int through=50,bool exact=false,bool noDup=false) {
        if (through<25 || through>50) return false;
        if (input.empty() || input.size()>4) return false;
        for (int id:input) if (id<0 || id>65535) return false;
        // сортировка вставками: std::sort на vector MSVC не считает в constexpr-контексте
        int sorted[4]={};
        for (int i=0;i<int(input.size());++i) {
            int value=input[i],j=i;
            while (j>0 && sorted[j-1]>value) { sorted[j]=sorted[j-1]; --j; }
            sorted[j]=value;
        }
        Rule rule;
        rule.size=int(input.size());
        for (int i=0;i<rule.size;++i) rule.ids[i]=sorted[i];
        rule.exact=exact;
        rule.noDup=noDup;
        if (!rule.valid()) return false;
        const auto key=keyOf(rule);
        for (const auto& existing:rules) if (keyOf(existing)==key) return false;
        rule.through=through;
        rules.push_back(rule);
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
    if (!rules.addRule({13,13}) || rules.addRule({13,13}) || rules.addRule({5})) return false;
    if (rules.decide({5,13,13,3})!=Roll || rules.decide({3,13,13,5})!=Roll ||
        rules.decide({13,13,13,13})!=Roll || rules.decide({5,13,3,5})!=Keep) return false;
    if (!rules.addRule({3,5,9,13}) || rules.decide({9,5,13,3})!=Roll ||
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
    if (!rules.addRule({3,1,2},50,true)) return false;   // состав пояса {1,1,2,3}: уникальные id, 1 дубль
    if (rules.addRule({2,3,1},50,true) || rules.addRule({1,2,-1,3},50,true) ||
        rules.addRule({1,2,3,65536},50,true) || rules.rules.size()!=1) return false;
    if (rules.addRule({3,1,2,1},50,true)) return false;   // повтор id в точном правиле — повреждение
    if (rules.decide({2,1,3,1})!=Roll || rules.decide({2,2,1,3})!=Roll) return false;
    if (rules.decide({1,1,2,4})!=Keep || rules.decide({1,2,3,4})!=Keep) return false;
    if (rules.decide({-1,1,2,3})!=Unknown) return false;
    if (!rules.addRule({5,9},50,true)) return false;   // уникальный состав пояса {5,5,5,9}
    if (rules.decide({9,5,5,5})!=Roll || rules.decide({5,9,9,5})!=Roll) return false;
    if (rules.decide({5,5,5,5})!=Keep || rules.decide({5,9,9,10})!=Keep) return false;
    if (!rules.addRule({100,200})) return false;
    if (rules.decide({400,300,200,100})!=Roll || rules.decide({300,400,500,600})!=Keep) return false;
    for (auto it=rules.rules.begin();it!=rules.rules.end();++it)
        if (duplicatesOf(*it)==1) { rules.rules.erase(it); break; }
    if (rules.decide({2,1,3,1})!=Keep || rules.decide({9,5,5,5})!=Roll) return false;
    return rules.rules.size()==2 && rules.decide({300,400,500,600})==Keep;
}());
static_assert([] {
    Rules rules;
    constexpr Legacy belt{11,5,11,8};
    if (!rules.addRule({11,5,8},31,true) || rules.decide(belt,31)!=Roll || rules.decide(belt,32)!=Keep ||
        rules.decide({5,5,8,11},32)!=Keep || rules.decide({8,8,5,11},25)!=Roll || rules.decide(belt)!=Unknown) return false;
    if (!rules.addRule({11,5},35) || rules.decide(belt,35)!=Roll || rules.decide(belt,36)!=Keep ||
        rules.decide({11,5,8,9},50)!=Roll || rules.addRule({5,11},30)) return false;   // то же неточное правило — дубликат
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
    if (!rk.addRule({1,2},30,false,true)) return false;
    if (!rk.rules[0].noDup) return false;
    Legacy dupBelt{1,1,2,3}, plainBelt{1,2,3,4};
    if (rk.decide(dupBelt,30)!=Keep) return false;
    if (rk.decide(plainBelt,30)!=Roll) return false;
    if (!rk.addRule({1,2},40)) return false;   // тот же состав без noDup — отдельное правило
    return rk.rules.size()==2;
}());
// (l) единая сущность: повторы id в неточном правиле, точное правило и границы
static_assert([] {
    Rules r;
    if (!r.addRule({13,13},30) || r.addRule({13,13},30)) return false;
    if (r.decide({13,3,7,12},30)!=Keep || r.decide({13,13,3,7},30)!=Roll) return false;
    if (r.addRule({5,11},30,true,true)) return false;   // noDup вместе с exact отклоняется
    if (r.addRule({5},30)) return false;               // одно Legacy неточным правилом не бывает
    if (!r.addRule({5},30,true) || !r.addRule({5,11},30,false,true) || r.rules.size()!=3) return false;
    if (keyOf(r.rules[0])==keyOf(r.rules[1]) || keyOf(r.rules[1])==keyOf(r.rules[2])) return false;
    if (duplicatesOf(r.rules[0])!=1 || duplicatesOf(r.rules[1])!=3) return false;
    return true;
}());
}
