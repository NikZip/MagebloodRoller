// Поведенческие тесты логики без UI. Сборка и запуск: tests.cmd
// Пояса и пороги — из реальных сценариев редактирования правил «без дублей».
#include "Roll.h"
#include "SalesRules.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int checks=0, failures=0;

void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) { ++failures; std::printf("FAIL: %s\n", what.c_str()); }
}

std::string resultName(roller::Result result) {
    switch (result) {
        case roller::Roll: return "Roll";
        case roller::Keep: return "Keep";
        default: return "Unknown";
    }
}

std::string stateName(sales::SaleState state) {
    switch (state) {
        case sales::SaleState::Conflict: return "Conflict";
        case sales::SaleState::Protected: return "Protected";
        default: return "None";
    }
}

constexpr int Gold=5, Silver=11, Ruby=9, Topaz=14;

struct Belt { const char* name; roller::Legacy ids; int duplicates; };

const Belt kBelts[]={
    {"Gold x4",                  {5,5,5,5},      3},   // контроль: Silver нет вообще
    {"Gold x3 + Silver",         {5,5,5,11},     2},
    {"Gold x2 + Silver x2",      {5,5,11,11},    2},
    {"Gold + Silver x3",         {5,11,11,11},   2},
    {"Gold + Silver + Ruby x2",  {5,11,9,9},     1},
    {"Gold + Silver + Ruby + Topaz", {5,11,9,14},0},
    {"Gold x2 + Silver + Ruby",  {5,5,11,9},     1},
};
const int kThresholds[]={25,30,35,45,50};

bool has(const roller::Legacy& values,int id) {
    for (int value:values) if (value==id) return true;
    return false;
}

roller::Rules rulesWithoutExcluded() {
    roller::Rules rules;      // по умолчанию исключены Ruby/Sapphire/Topaz
    rules.excluded.clear();
    return rules;
}

history::Sale saleOf(const Belt& belt,int effect) {
    history::Sale sale;
    sale.hasLegacy=true;
    sale.legacy=belt.ids;
    sale.effect=effect;
    return sale;
}

void testBeltTable() {
    for (const Belt& belt:kBelts) {
        const auto group=roller::groupOf(belt.ids);
        check(group.has_value(),std::string("группа определена: ")+belt.name);
        if (!group) continue;
        check(group->duplicates==belt.duplicates,
              std::string("дубликаты в таблице: ")+belt.name+" ожидалось "+std::to_string(belt.duplicates)
              +" получено "+std::to_string(group->duplicates));
        check(has(belt.ids,Gold),std::string("пояс содержит Gold: ")+belt.name);
    }
}

// Матрица: 7 поясов × 5 порогов правила × 5 эффектов продажи × {с «без дублей», без}.
void testDecideMatrix() {
    for (const Belt& belt:kBelts) {
        for (int noDup=0;noDup<2;++noDup) {
            for (int through:kThresholds) {
                for (int effect:kThresholds) {
                    auto rules=rulesWithoutExcluded();
                    rules.addCombination({Gold,Silver},through,noDup!=0);
                    const bool matched=has(belt.ids,Gold)&&has(belt.ids,Silver)&&(belt.duplicates==0||noDup==0);
                    const bool wantRoll=matched&&(through==50||effect<=through);
                    const auto got=rules.decide(belt.ids,effect);
                    if (got!=(wantRoll?roller::Roll:roller::Keep)) {
                        check(false,std::string(belt.name)+" | правило {Gold,Silver} до "+std::to_string(through)+"%"
                                  +(noDup?", без дублей":"")+" | эффект "+std::to_string(effect)+"%"
                                  +" | ожидалось "+resultName(wantRoll?roller::Roll:roller::Keep)
                                  +" получено "+resultName(got));
                    } else ++checks;
                }
            }
        }
    }
}

void testNoDupSpotChecks() {
    {   // пояс без дублей — под правило «без дублей» попадает
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},30,true);
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Roll,"plain-пояс рероллится правилом без дублей");
    }
    {   // любой пояс с дублями — не попадает, даже при «Все %»
        for (const Belt& belt:kBelts) {
            if (belt.duplicates==0) continue;
            auto rules=rulesWithoutExcluded();
            rules.addCombination({Gold,Silver},50,true);
            check(rules.decide(belt.ids,50)==roller::Keep,
                  std::string(belt.name)+" не рероллится правилом без дублей при 50%");
        }
    }
    {   // то же сочетание без чекбокса — отдельное правило, покрывает и дубли, и plain
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},30,true);
        check(rules.addCombination({Gold,Silver},30,false),"то же сочетание без дублей-флага — отдельное правило");
        check(rules.combinations.size()==2,"два правила рядом");
        check(rules.decide({Gold,Gold,Silver,Silver},30)==roller::Roll,"обычное правило берёт пояс с дублями");
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Roll,"обычное правило берёт plain-пояс");
        check(!rules.addCombination({Gold,Silver},30,false),"дубликат правила отклонён");
    }
}

void testGroupRuleInteraction() {
    {   // правило группы (учитывает дубли по построению) + правило-сочетание без дублей
        auto rules=rulesWithoutExcluded();
        rules.excludeGroup({Gold,Silver,Silver,Silver},45);
        rules.addCombination({Gold,Silver},25,true);
        check(rules.decide({Gold,Silver,Silver,Silver},30)==roller::Roll,"группа {Gold,Silver} 3 дублей рероллится правилом группы");
        check(rules.decide({Gold,Silver,Ruby,Topaz},25)==roller::Roll,"plain-пояс рероллится сочетанием до 25%");
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Keep,"plain-пояс с эффектом 30% выше порога 25% — keep");
        check(rules.decide({Gold,Silver,Silver,Silver},50)==roller::Keep,"пояс с дублями и эффектом 50% выше порога группы 45% — keep");
    }
    {   // группа и сочетание сработали вместе — берётся больший порог
        auto rules=rulesWithoutExcluded();
        rules.excludeGroup({Gold,Silver,Silver,Ruby},45);   // группа {Gold,Silver,Ruby}, 1 дубль
        rules.addCombination({Gold,Silver},25,false);
        check(rules.decide({Gold,Gold,Silver,Ruby},30)==roller::Roll,"пояс берёт максимум: группа 45% > сочетание 25%");
        check(rules.decide({Gold,Gold,Silver,Ruby},50)==roller::Keep,"эффект выше обоих порогов — keep");
    }
    {   // noDup-сочетание не «закрывает» группу с дублями
        auto rules=rulesWithoutExcluded();
        const roller::GroupRule group{{{Gold,Silver,-1,-1},2},45};
        rules.combinations.push_back(roller::Combo{50,{Gold,Silver,-1,-1},2,true});
        check(!sales::groupCovered(rules,group),"noDup-сочетание не покрывает группу с дублями");
        rules.combinations[0].noDup=false;
        check(sales::groupCovered(rules,group),"обычное сочетание покрывает группу с дублями");
    }
}

void testCoverageCount() {
    auto rules=rulesWithoutExcluded();
    for (const Belt& belt:kBelts) rules.excludeGroup(belt.ids,50);
    // уникальных групп четыре: {Gold}3, {Gold,Silver}2, {Gold,Silver,Ruby}1, {Gold,Silver,Ruby,Topaz}0
    check(rules.groups.size()==4,"четыре уникальных группы из семи поясов");
    check(sales::comboGroupCount(rules,roller::Combo{50,{Gold,Silver,-1,-1},2,false})==3,
          "обычное сочетание {Gold,Silver} покрывает 3 группы");
    check(sales::comboGroupCount(rules,roller::Combo{50,{Gold,Silver,-1,-1},2,true})==1,
          "сочетание {Gold,Silver} без дублей покрывает 1 группу");
}

void testSalesVerdicts() {
    {   // конфликт только у plain-пояса
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},30,true);
        const auto beltWithDups=kBelts[1];
        check(sales::saleVerdict(rules,saleOf(beltWithDups,30)).state==sales::SaleState::None,
              "продажа пояса с дублями не конфликтует с правилом без дублей");
        const auto verdict=sales::saleVerdict(rules,saleOf(kBelts[5],30));
        check(verdict.state==sales::SaleState::Conflict&&verdict.rule==0,
              "продажа plain-пояса конфликтует с правилом без дублей");
    }
    {   // защита: порог ниже эффекта продажи
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},45,false);
        check(sales::saleVerdict(rules,saleOf(kBelts[2],50)).state==sales::SaleState::Protected,
              "продажа с эффектом 50% под правилом до 45% — защита");
    }
    {   // понижение и удаление правил по продаже
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},45,true);
        rules.addCombination({Gold,Silver},45,false);
        check(sales::lowerCombosForSale(rules,saleOf(kBelts[1],40))==1,
              "продажа пояса с дублями понижает только обычное правило");
        check(rules.combinations[0].through==45&&rules.combinations[1].through==39,
              "noDup-правило не тронуто, обычное понижено до 39%");
        auto drop=rulesWithoutExcluded();
        drop.addCombination({Gold,Silver},45,true);
        check(sales::dropCombosForSale(drop,saleOf(kBelts[5],50))==1&&drop.combinations.empty(),
              "продажа plain-пояса убирает noDup-правило");
        auto keep=rulesWithoutExcluded();
        keep.addCombination({Gold,Silver},45,true);
        check(sales::dropCombosForSale(keep,saleOf(kBelts[3],50))==0&&!keep.combinations.empty(),
              "продажа пояса с дублями не убирает noDup-правило");
    }
}

void testExcludedStillWins() {
    {   // Ruby и Topaz по умолчанию исключены: пояс с ними рероллится всегда
        auto rules=rulesWithoutExcluded();
        rules.excluded={Ruby,Topaz};
        rules.addCombination({Gold,Silver},50,true);
        check(rules.decide({Gold,Silver,Ruby,Topaz},50)==roller::Roll,
              "исключённый Legacy рероллится независимо от правила без дублей");
    }
    {   // без исключённых Legacy тот же пояс уходит под правило и стоит при эффекте выше порога
        auto rules=rulesWithoutExcluded();
        rules.addCombination({Gold,Silver},30,true);
        check(rules.decide({Gold,Silver,3,13},25)==roller::Roll,
              "пояс без исключённых Legacy рероллится правилом без дублей");
        check(rules.decide({Gold,Silver,3,13},35)==roller::Keep,
              "пояс без исключённых Legacy стоит при эффекте выше порога");
    }
}

}  // namespace

int main() {
    testBeltTable();
    testDecideMatrix();
    testNoDupSpotChecks();
    testGroupRuleInteraction();
    testCoverageCount();
    testSalesVerdicts();
    testExcludedStillWins();
    std::printf("%d проверок, %d провалов\n",checks,failures);
    return failures==0?0:1;
}