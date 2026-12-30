#pragma once
#include "core/Constants.h"
#include "core/Roll.h"
#include "net/TradeHistory.h"
#include <algorithm>
#include <vector>

namespace sales {

enum class SaleState { Conflict, Protected, None };

// rule — индекс неточного правила-владельца, groupRule — индекс точного; оба индексируют rules.rules.
struct SaleVerdict {
    SaleState state=SaleState::None;
    bool valid=false;
    int rule=-1;
    int groupRule=-1;
    int through=0;        // самый высокий порог, действующий на этот пояс
    int groupThrough=0;   // порог точного правила этого состава (0 — такого правила нет)
};

constexpr SaleVerdict saleVerdict(const roller::Rules& rules, const history::Sale& sale) {
    const auto group=roller::groupOf(sale.legacy);
    if (!sale.hasLegacy || !group || sale.effect<kv::kEffectMin || sale.effect>kv::kEffectMax) return {};
    for (int id:sale.legacy)
        if (rules.isExcluded(id)) return {SaleState::Conflict,true,-1,-1,0};
    int gThrough=0,gRule=-1;
    for (int i=0;i<int(rules.rules.size());++i) {
        const auto& rule=rules.rules[i];
        if (!rule.exact || !rules.matchesSale(sale.legacy,*group,rule)) continue;
        if (rule.through>gThrough) { gThrough=rule.through; gRule=i; }
    }
    int cThrough=0,cRule=-1;
    for (int i=0;i<int(rules.rules.size());++i) {
        const auto& rule=rules.rules[i];
        if (rule.exact || !rules.matchesSale(sale.legacy,*group,rule)) continue;
        if (rule.through>cThrough) { cThrough=rule.through; cRule=i; }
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
        // счётчик конфликтов ведётся по владельцу конфликта; владелец точного правила приоритетен
        if (v.state!=SaleState::Conflict) continue;
        const int owner=v.groupRule>=0?v.groupRule:v.rule;
        if (owner>=0 && owner<int(conflictPerRule.size())) ++conflictPerRule[owner];
    }
}

// Сколько точных правил покрывает неточное (превью в конструкторе), без учёта порога.
constexpr int coverageCount(const roller::Rules& rules, const roller::Rule& rule) {
    int count=0;
    for (const auto& target:rules.rules) {
        if (!target.exact) continue;
        if (rule.noDup && target.size<4) continue;
        bool all=true;
        for (int i=0;i<rule.size;++i) {
            bool found=false;
            for (int j=0;j<4;++j) if (target.ids[j]==rule.ids[i]) { found=true; break; }
            if (!found) { all=false; break; }
        }
        if (all) ++count;
    }
    return count;
}

// Покрыто ли точное правило более слабым по составу неточным (используется «скрыть покрытыми»).
constexpr bool ruleCovered(const roller::Rules& rules, const roller::Rule& target) {
    if (!target.exact) return false;
    for (const auto& cover:rules.rules)
        if (rules.containsAll(target.ids,4-target.size,cover) && cover.through>=target.through) return true;
    return false;
}

constexpr int lowerRulesForSale(roller::Rules& rules, const history::Sale& sale) {
    const auto v=saleVerdict(rules,sale);
    if (!v.valid || (v.state==SaleState::Conflict && v.rule==-1 && v.groupRule==-1)) return 0;
    if (sale.effect<=kv::kEffectMin) return 0;
    const int newThrough=(std::min)(49,sale.effect-1);
    const auto group=roller::groupOf(sale.legacy);   // валидность гарантирована saleVerdict
    int changed=0;
    for (auto& rule:rules.rules)
        if (!rule.exact && rules.containsAll(sale.legacy,group->duplicates,rule) && rule.through>=sale.effect) {
            rule.through=newThrough; ++changed;
        }
    return changed;
}

constexpr int dropRulesForSale(roller::Rules& rules, const history::Sale& sale) {
    const auto v=saleVerdict(rules,sale);
    if (!v.valid || (v.state==SaleState::Conflict && v.rule==-1 && v.groupRule==-1)) return 0;
    int removed=0;
    const auto group=roller::groupOf(sale.legacy);   // валидность гарантирована saleVerdict
    for (auto it=rules.rules.begin();it!=rules.rules.end();) {
        if (!it->exact && rules.containsAll(sale.legacy,group->duplicates,*it)) { it=rules.rules.erase(it); ++removed; }
        else ++it;
    }
    return removed;
}

constexpr roller::Rule manualRule(int through,const std::array<int,4>& ids,int size,bool noDup=false) {
    roller::Rule rule;
    rule.ids=ids;
    rule.size=size;
    rule.through=through;
    rule.noDup=noDup;
    return rule;
}

constexpr bool selfTestVerdicts() {
    // (a) конфликт/защита по неточному правилу: {1,5} до 30; effect=25 → Conflict, effect=31 → Protected.
    history::Sale s1{}; s1.hasLegacy=true; s1.effect=25; s1.legacy={1,5,12,4};
    history::Sale s2{}; s2.hasLegacy=true; s2.effect=31; s2.legacy={1,5,12,4};
    roller::Rules r1;
    if (!r1.addRule({1,5},30)) return false;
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
    // (c) always-excluded: Conflict rule=-1; фиксы не трогают правила (ранний возврат 0).
    history::Sale s7{}; s7.hasLegacy=true; s7.effect=40; s7.legacy={9,5,12,4};
    roller::Rules ex; ex.excluded={9}; ex.addRule({5,12},50);
    v=saleVerdict(ex,s7);
    if (v.state!=SaleState::Conflict || v.rule!=-1) return false;
    if (lowerRulesForSale(ex,s7)!=0 || dropRulesForSale(ex,s7)!=0) return false;
    if (ex.rules.size()!=1 || ex.rules[0].through!=50) return false;
    if (saleVerdict(ex,s7).rule!=-1) return false;  // after no-op fixes still conflict via excluded
    return true;
}

constexpr bool selfTestLowerDrop() {
    // (d) понижение: правило {1,5} 30, sale effect=30 → through 29, Protected.
    roller::Rules r2; r2.addRule({1,5},30);
    history::Sale s8{}; s8.hasLegacy=true; s8.effect=30; s8.legacy={1,5,12,4};
    if (lowerRulesForSale(r2,s8)!=1 || r2.rules[0].through!=29) return false;
    if (saleVerdict(r2,s8).state!=SaleState::Protected) return false;
    // (e) effect=25: понижение невозможно (24<25), только удаление.
    roller::Rules r3; r3.addRule({1,5},50); r3.addRule({1,12},30);
    history::Sale s9{}; s9.hasLegacy=true; s9.effect=25; s9.legacy={1,5,12,4};
    if (lowerRulesForSale(r3,s9)!=0) return false;
    if (dropRulesForSale(r3,s9)!=2 || !r3.rules.empty()) return false;
    if (saleVerdict(r3,s9).state!=SaleState::None) return false;
    // (f) through=50 vs effect=50: конфликт; фикс min(49,49)=49 → Protected.
    roller::Rules r4; r4.addRule({1,5},50);
    history::Sale s10{}; s10.hasLegacy=true; s10.effect=50; s10.legacy={1,5,12,4};
    if (saleVerdict(r4,s10).state!=SaleState::Conflict) return false;
    if (lowerRulesForSale(r4,s10)!=1 || r4.rules[0].through!=49) return false;
    if (saleVerdict(r4,s10).state!=SaleState::Protected) return false;
    return true;
}

constexpr bool ownerG() {
    // (g) точное правило конфликтует само (40 >= effect=35) при неточном 30 → причина точного: rule=-1, groupRule=0.
    roller::Rules r5; r5.addRule({1,4,5,12},40,true); r5.addRule({1,5},30);
    history::Sale s11{}; s11.hasLegacy=true; s11.effect=35; s11.legacy={1,4,5,12};
    const auto v=saleVerdict(r5,s11);
    if (v.state!=SaleState::Conflict || v.through!=40 || v.rule!=-1 || v.groupRule!=0 || v.groupThrough!=40) return false;
    return true;
}

constexpr bool ownerG2() {
    history::Sale s11{}; s11.hasLegacy=true; s11.effect=35; s11.legacy={1,4,5,12};
    // (g2) неточное сильнее точного (50>40), но точное само конфликтует (40>=35) → причина точного.
    roller::Rules r5b; r5b.addRule({1,4,5,12},40,true); r5b.addRule({1,5},50);
    const auto v=saleVerdict(r5b,s11);
    if (v.state!=SaleState::Conflict || v.rule!=-1 || v.groupRule!=0 || v.through!=50 || v.groupThrough!=40) return false;
    return true;
}

constexpr bool ownerG3() {
    history::Sale s11{}; s11.hasLegacy=true; s11.effect=35; s11.legacy={1,4,5,12};
    // (g3) точное ниже effect (30<35), неточное конфликтует (50>=35) → причина неточного.
    roller::Rules r5c; r5c.addRule({1,4,5,12},30,true); r5c.addRule({1,5},50);
    const auto v=saleVerdict(r5c,s11);
    if (v.state!=SaleState::Conflict || v.rule!=1 || v.groupRule!=-1 || v.groupThrough!=30) return false;   // неточное правило — индекс 1
    return true;
}

constexpr bool ownerG4() {
    history::Sale s11{}; s11.hasLegacy=true; s11.effect=35; s11.legacy={1,4,5,12};
    // (g4) равные пороги 40/40, effect=35 → точное правило приоритетно: rule=-1.
    roller::Rules r5d; r5d.addRule({1,4,5,12},40,true); r5d.addRule({1,5},40);
    const auto v=saleVerdict(r5d,s11);
    if (v.state!=SaleState::Conflict || v.rule!=-1 || v.groupRule!=0) return false;
    return true;
}

constexpr bool selfTestCoverage() {
    // (h) coverageCount / ruleCovered (состав; containsAll через used[]).
    roller::Rules r6;
    r6.addRule({1,5,2,3},30,true); r6.addRule({1,5,4},35,true); r6.addRule({1,6,2,3},40,true);
    const auto pair=manualRule(50,{1,5,-1,-1},2);
    if (coverageCount(r6,pair)!=2) return false;             // {1,2,3,5} и {1,4,5} содержат {1,5}
    if (coverageCount(r6,manualRule(50,{1,9,-1,-1},2))!=0) return false;
    // ruleCovered: состав + неточный порог >= порог точного.
    roller::Rules r7; r7.addRule({1,5},40);
    roller::Rules weak; weak.addRule({1,4,5},35,true);   // уникальный состав {1,4,5}, 1 дубль
    if (!ruleCovered(r7,weak.rules[0])) return false;              // 40 >= 35, состав покрыт
    roller::Rules strong; strong.addRule({1,4,5},50,true);
    if (ruleCovered(r7,strong.rules[0])) return false;             // 40 < 50 → не покрыта
    // (i) правило с повторами: {1,1} НЕ покрывает точное {1,5,5,5} — в составе только один слот 1.
    roller::Rules r8; r8.addRule({1,1},30);
    roller::Rules dupTarget; dupTarget.addRule({1,5},30,true);
    if (ruleCovered(r8,dupTarget.rules[0])) return false;
    return true;
}

constexpr bool selfTestCounters() {
    history::Sale s1{}; s1.hasLegacy=true; s1.effect=25; s1.legacy={1,5,12,4};
    // (j) saleVerdicts: пересечение правил и равные пороги → победитель первый в исходном порядке.
    roller::Rules r9; r9.addRule({1,5},30); r9.addRule({1,12},30);
    std::vector<const history::Sale*> ptrs{&s1};            // s1: effect=25, legacy={1,5,12,4} — подходит обоим
    std::vector<sales::SaleVerdict> out; std::vector<int> cpr(r9.rules.size(),0);
    saleVerdicts(r9,ptrs.data(),ptrs.size(),out,cpr);
    if (out.size()!=1 || !out[0].valid || out[0].state!=SaleState::Conflict || out[0].rule!=0) return false;
    if (cpr.size()!=2 || cpr[0]!=1 || cpr[1]!=0) return false;
    // (k) noDup-правило не конфликтует с поясом с дублями и конфликтует с plain-поясом.
    roller::Rules rk; rk.addRule({1,2},30,false,true);
    history::Sale sd{}; sd.hasLegacy=true; sd.effect=30; sd.legacy={1,1,2,3};
    history::Sale sp{}; sp.hasLegacy=true; sp.effect=30; sp.legacy={1,2,3,4};
    if (saleVerdict(rk,sd).state!=SaleState::None) return false;
    auto vp=saleVerdict(rk,sp);
    if (vp.state!=SaleState::Conflict || vp.rule!=0) return false;
    // coverageCount считает только точные правила без дублей
    roller::Rules rg; rg.addRule({1,2,3},30,true); rg.addRule({1,2,3,4},30,true);
    if (coverageCount(rg,manualRule(30,{1,2,-1,-1},2,true))!=1) return false;
    // понижение и удаление по продаже задевают только неточные правила
    roller::Rules rl; rl.addRule({1,2},30,false,true); rl.addRule({1,2},40); rl.addRule({1,2},45,true);
    history::Sale sl{}; sl.hasLegacy=true; sl.effect=30; sl.legacy={1,2,3,4};
    if (lowerRulesForSale(rl,sl)!=2 || rl.rules[0].through!=29 || rl.rules[1].through!=29) return false;
    if (rl.rules[2].through!=45) return false;   // точное правило не понижается
    return true;
}
constexpr bool selfTest() {
    return selfTestVerdicts() && selfTestLowerDrop() && ownerG() && ownerG2()
        && ownerG3() && ownerG4() && selfTestCoverage() && selfTestCounters();
}
// Проверки раздельно: при провале MSVC показывает, какой сценарий сломан.
static_assert(selfTestVerdicts(),"sales a-c");
static_assert(selfTestLowerDrop(),"sales d-f");
static_assert(ownerG(),"sales g");
static_assert(ownerG2(),"sales g2");
static_assert(ownerG3(),"sales g3");
static_assert(ownerG4(),"sales g4");
static_assert(selfTestCoverage(),"sales h-i");
static_assert(selfTestCounters(),"sales j-k");
static_assert(selfTest(),"sales all");
}  // namespace sales
