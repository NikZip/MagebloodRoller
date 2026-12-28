#pragma once
#include "Roll.h"
#include "TradeHistory.h"
#include <algorithm>
#include <vector>

namespace sales {

enum class SaleState { Conflict, Protected, None };

struct SaleVerdict {
    SaleState state=SaleState::None;
    bool valid=false;
    int rule=-1;
    int groupRule=-1;
    int through=0;        // самый высокий порог, действующий на этот пояс
    int groupThrough=0;   // порог именно той группы, что дала этот состав (0 — группы нет)
};

constexpr SaleVerdict saleVerdict(const roller::Rules& rules, const history::Sale& sale) {
    const auto group=roller::groupOf(sale.legacy);
    if (!sale.hasLegacy || !group || sale.effect<25 || sale.effect>50) return {};
    for (int id:sale.legacy)
        if (rules.isExcluded(id)) return {SaleState::Conflict,true,-1,-1,0};
    int gThrough=0,gRule=-1;
    for (int i=0;i<int(rules.groups.size());++i)
        if (*group==rules.groups[i] && rules.groups[i].through>gThrough) { gThrough=rules.groups[i].through; gRule=i; }
    int cThrough=0,cRule=-1;
    for (int i=0;i<int(rules.combinations.size());++i) {
        const auto& combo=rules.combinations[i];
        if (rules.containsAll(sale.legacy,combo,group->duplicates) && combo.through>cThrough) { cThrough=combo.through; cRule=i; }
    }
    SaleVerdict result;
    result.valid=true;
    result.through=(std::max)(gThrough,cThrough);
    result.groupThrough=gThrough;
    if (gThrough>=sale.effect) { result.state=SaleState::Conflict; result.groupRule=gRule; return result; }
    if (cThrough>=sale.effect) { result.state=SaleState::Conflict; result.rule=cRule; return result; }
    if (result.through>0) {
        result.state=SaleState::Protected;
        result.rule=cThrough>0?cRule:-1;
        result.groupRule=(gThrough>=cThrough&&gThrough>0)?gRule:-1;
        return result;
    }
    result.state=SaleState::None;
    return result;
}

constexpr void saleVerdicts(const roller::Rules& rules, const history::Sale* const* sales, size_t n,
                            std::vector<SaleVerdict>& out, std::vector<int>& conflictPerRule) {
    out.clear();
    for (int& c:conflictPerRule) c=0;
    for (size_t i=0;i<n;++i) {
        const auto v=saleVerdict(rules,*sales[i]);
        out.push_back(v);
        if (v.state==SaleState::Conflict && v.rule>=0 && v.rule<int(conflictPerRule.size())) ++conflictPerRule[v.rule];
    }
}

constexpr int comboGroupCount(const roller::Rules& rules, const roller::Combo& combo) {
    int count=0;
    for (const auto& group:rules.groups) {
        if (combo.noDup && group.duplicates>0) continue;
        bool all=true;
        for (int i=0;i<combo.size;++i) {
            bool found=false;
            for (int j=0;j<4;++j) if (group.ids[j]==combo.ids[i]) { found=true; break; }
            if (!found) { all=false; break; }
        }
        if (all) ++count;
    }
    return count;
}

constexpr bool groupCovered(const roller::Rules& rules, const roller::GroupRule& group) {
    for (const auto& combo:rules.combinations)
        if (rules.containsAll(group.ids,combo,group.duplicates) && combo.through>=group.through) return true;
    return false;
}

constexpr int lowerCombosForSale(roller::Rules& rules, const history::Sale& sale) {
    const auto v=saleVerdict(rules,sale);
    if (!v.valid || (v.state==SaleState::Conflict && v.rule==-1 && v.groupRule==-1)) return 0;
    if (sale.effect<=25) return 0;
    const int newThrough=(std::min)(49,sale.effect-1);
    const auto group=roller::groupOf(sale.legacy);   // валидность гарантирована saleVerdict
    int changed=0;
    for (auto& combo:rules.combinations)
        if (rules.containsAll(sale.legacy,combo,group->duplicates) && combo.through>=sale.effect) { combo.through=newThrough; ++changed; }
    return changed;
}

constexpr int dropCombosForSale(roller::Rules& rules, const history::Sale& sale) {
    const auto v=saleVerdict(rules,sale);
    if (!v.valid || (v.state==SaleState::Conflict && v.rule==-1 && v.groupRule==-1)) return 0;
    int removed=0;
    const auto group=roller::groupOf(sale.legacy);   // валидность гарантирована saleVerdict
    for (auto it=rules.combinations.begin();it!=rules.combinations.end();) {
        if (rules.containsAll(sale.legacy,*it,group->duplicates)) { it=rules.combinations.erase(it); ++removed; }
        else ++it;
    }
    return removed;
}

constexpr bool selfTest() {
    // (a) combo-конфликт/защита: правило {1,5} до 30; effect=25 → Conflict, effect=31 → Protected.
    history::Sale s1{}; s1.hasLegacy=true; s1.effect=25; s1.legacy={1,5,12,4};
    history::Sale s2{}; s2.hasLegacy=true; s2.effect=31; s2.legacy={1,5,12,4};
    roller::Rules r1;
    if (!r1.addCombination({1,5},30)) return false;
    auto v=saleVerdict(r1,s1);
    if (!v.valid || v.state!=SaleState::Conflict || v.rule!=0 || v.through!=30 || v.groupThrough!=0) return false;
    v=saleVerdict(r1,s2);
    if (v.state!=SaleState::Protected || v.rule!=0) return false;
    // (b) невалидные входы: !hasLegacy, effect 24/51/-1, невалидный id → None, valid=false.
    history::Sale s3{}; s3.hasLegacy=false; s3.effect=30; s3.legacy={1,5,12,4};
    if (saleVerdict(r1,s3).state!=SaleState::None || saleVerdict(r1,s3).valid) return false;
    history::Sale s4{}; s4.hasLegacy=true; s4.effect=24; s4.legacy={1,5,12,4};
    if (saleVerdict(r1,s4).state!=SaleState::None) return false;
    history::Sale s5{}; s5.hasLegacy=true; s5.effect=51; s5.legacy={1,5,12,4};
    if (saleVerdict(r1,s5).state!=SaleState::None) return false;
    history::Sale s6{}; s6.hasLegacy=true; s6.effect=-1; s6.legacy={1,5,12,4};
    if (saleVerdict(r1,s6).state!=SaleState::None) return false;
    history::Sale s6b{}; s6b.hasLegacy=true; s6b.effect=30; s6b.legacy={-1,5,12,4};
    if (saleVerdict(r1,s6b).state!=SaleState::None) return false;
    // (c) always-excluded: Conflict rule=-1; фиксы не трогают combo (ранний возврат 0).
    history::Sale s7{}; s7.hasLegacy=true; s7.effect=40; s7.legacy={9,5,12,4};
    roller::Rules ex; ex.excluded={9}; ex.addCombination({5,12},50);
    v=saleVerdict(ex,s7);
    if (v.state!=SaleState::Conflict || v.rule!=-1) return false;
    if (lowerCombosForSale(ex,s7)!=0 || dropCombosForSale(ex,s7)!=0) return false;
    if (ex.combinations.size()!=1 || ex.combinations[0].through!=50) return false;
    if (saleVerdict(ex,s7).rule!=-1) return false;  // after no-op fixes still conflict via excluded
    // (d) lowering: rule {1,5} 30, sale effect=30 → through 29, Protected.
    roller::Rules r2; r2.addCombination({1,5},30);
    history::Sale s8{}; s8.hasLegacy=true; s8.effect=30; s8.legacy={1,5,12,4};
    if (lowerCombosForSale(r2,s8)!=1 || r2.combinations[0].through!=29) return false;
    if (saleVerdict(r2,s8).state!=SaleState::Protected) return false;
    // (e) effect=25: lowering невозможен (24<25), только drop.
    roller::Rules r3; r3.addCombination({1,5},50); r3.addCombination({1,12},30);
    history::Sale s9{}; s9.hasLegacy=true; s9.effect=25; s9.legacy={1,5,12,4};
    if (lowerCombosForSale(r3,s9)!=0) return false;
    if (dropCombosForSale(r3,s9)!=2 || !r3.combinations.empty()) return false;
    if (saleVerdict(r3,s9).state!=SaleState::None) return false;
    // (f) through=50 vs effect=50: конфликт; fixed min(49,49)=49 → Protected.
    roller::Rules r4; r4.addCombination({1,5},50);
    history::Sale s10{}; s10.hasLegacy=true; s10.effect=50; s10.legacy={1,5,12,4};
    if (saleVerdict(r4,s10).state!=SaleState::Conflict) return false;
    if (lowerCombosForSale(r4,s10)!=1 || r4.combinations[0].through!=49) return false;
    if (saleVerdict(r4,s10).state!=SaleState::Protected) return false;
    // (g) группа конфликтует сама (gThrough=40 >= effect=35) при combo 30 → причина группы: rule=-1, groupRule=0.
    roller::Rules r5; r5.excludeGroup({1,4,5,12},40); r5.addCombination({1,5},30);
    history::Sale s11{}; s11.hasLegacy=true; s11.effect=35; s11.legacy={1,4,5,12};
    v=saleVerdict(r5,s11);
    if (v.state!=SaleState::Conflict || v.through!=40 || v.rule!=-1 || v.groupRule!=0 || v.groupThrough!=40) return false;
    // (g2) combo сильнее группы (50>40), но группа сама конфликтует (40>=35) → combo-фикс не спасает → причина группы.
    roller::Rules r5b; r5b.excludeGroup({1,4,5,12},40); r5b.addCombination({1,5},50);
    v=saleVerdict(r5b,s11);
    if (v.state!=SaleState::Conflict || v.rule!=-1 || v.groupRule!=0 || v.through!=50 || v.groupThrough!=40) return false;
    // (g3) группа ниже effect (30<35), combo конфликтует (50>=35) → причина combo: rule=0, groupRule=-1.
    roller::Rules r5c; r5c.excludeGroup({1,4,5,12},30); r5c.addCombination({1,5},50);
    v=saleVerdict(r5c,s11);
    if (v.state!=SaleState::Conflict || v.rule!=0 || v.groupRule!=-1 || v.groupThrough!=30) return false;
    // (g4) равные пороги 40/40, effect=35 → группа приоритетна (combo-фикс не нужен): rule=-1.
    roller::Rules r5d; r5d.excludeGroup({1,4,5,12},40); r5d.addCombination({1,5},40);
    v=saleVerdict(r5d,s11);
    if (v.state!=SaleState::Conflict || v.rule!=-1 || v.groupRule!=0) return false;
    // (h) comboGroupCount / groupCovered (состав; containsAll через used[]).
    roller::Rules r6;
    r6.excludeGroup({1,5,2,3},30); r6.excludeGroup({1,5,4,4},35); r6.excludeGroup({1,6,2,3},40);
    roller::Combo pair{50,{1,5,-1,-1},2};
    if (comboGroupCount(r6,pair)!=2) return false;          // {1,5,2,3} и {1,5,4,4} содержат {1,5}
    if (comboGroupCount(r6,roller::Combo{50,{1,9,-1,-1},2})!=0) return false;
    // groupCovered: состав + combo.through >= group.through.
    roller::Combo c40{40,{1,5,-1,-1},2};
    roller::Rules r7; r7.addCombination({1,5},40);
    roller::GroupRule g1{roller::Group{{1,4,5,-1},1},35};   // уникальные ids {1,4,5}, 1 дубль
    if (!groupCovered(r7,g1)) return false;                 // 40 >= 35, состав покрыт
    roller::GroupRule g2{roller::Group{{1,4,5,-1},1},50};
    if (groupCovered(r7,g2)) return false;                  // 40 < 50 → не покрыта
    // (i) старый журнал с повторами: combo {1,1} НЕ покрывает группу {1,5,5,5} — в группе только один слот 1, второму не хватает пары.
    roller::Rules r8; r8.addCombination({1,1},30);          // допустимо: дубли в combo из старого журнала
    roller::GroupRule g3{roller::Group{{1,5,-1,-1},2},30}; // {1,5,5,5}
    if (groupCovered(r8,g3)) return false;                  // combo {1,1} не содержит 5
    // (j) saleVerdicts: пересечение правил и равные пороги → победитель первый в исходном порядке.
    roller::Rules r9; r9.addCombination({1,5},30); r9.addCombination({1,12},30);
    std::vector<const history::Sale*> ptrs{&s1};            // s1: effect=25, legacy={1,5,12,4} — подходит обоим
    std::vector<sales::SaleVerdict> out; std::vector<int> cpr(r9.combinations.size(),0);
    saleVerdicts(r9,ptrs.data(),ptrs.size(),out,cpr);
    if (out.size()!=1 || !out[0].valid || out[0].state!=SaleState::Conflict || out[0].rule!=0) return false;
    if (cpr.size()!=2 || cpr[0]!=1 || cpr[1]!=0) return false;
    // (k) noDup-правило не конфликтует с поясом с дублями и конфликтует с plain-поясом.
    roller::Rules rk; rk.addCombination({1,2},30,true);
    history::Sale sd{}; sd.hasLegacy=true; sd.effect=30; sd.legacy={1,1,2,3};
    history::Sale sp{}; sp.hasLegacy=true; sp.effect=30; sp.legacy={1,2,3,4};
    if (saleVerdict(rk,sd).state!=SaleState::None) return false;
    auto vp=saleVerdict(rk,sp);
    if (vp.state!=SaleState::Conflict || vp.rule!=0) return false;
    // comboGroupCount считает только группы без дублей
    roller::Rules rg; rg.excludeGroup({1,2,3,3},30); rg.excludeGroup({1,2,3,4},30);
    if (comboGroupCount(rg,roller::Combo{30,{1,2,-1,-1},2,true})!=1) return false;
    // lowerCombosForSale понижает правила состава пояса без дублей
    roller::Rules rl; rl.addCombination({1,2},30,true); rl.addCombination({1,2},40);
    history::Sale sl{}; sl.hasLegacy=true; sl.effect=30; sl.legacy={1,2,3,4};
    if (lowerCombosForSale(rl,sl)!=2 || rl.combinations[0].through!=29 || rl.combinations[1].through!=29) return false;
    return true;
}
static_assert(selfTest());
}  // namespace sales