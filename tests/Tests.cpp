// Поведенческие тесты логики без UI. Сборка и запуск: tests.cmd
// Пояса и пороги — из реальных сценариев редактирования правил «без дублей».
#include "core/Journal.h"
#include "core/JournalFiles.h"
#include "core/LegacyColors.h"
#include "core/Roll.h"
#include "core/SalesRules.h"
#include "core/SalesSummary.h"
#include "core/SaleLabel.h"
#include "core/RuleEditor.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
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

std::vector<int> uniqueIds(const roller::Legacy& values) {
    auto sorted=values;
    std::sort(sorted.begin(),sorted.end());
    const auto end=std::unique(sorted.begin(),sorted.end());
    return {sorted.begin(),end};
}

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

// Корпус решений кора: то же самое должно возвращаться и после слияния сущностей правил.
// Снят до рефактора одноразовой программой (tmp/golden-digest.cpp), comparisons=2152960.
constexpr unsigned long long kGoldenDigest=0x794c29ad9d0064cdULL;
constexpr int kGoldenAlphabet[]={5,9,11,13};

struct RuleSpec { std::vector<int> ids; bool exact; bool noDup; int through; };

std::vector<RuleSpec> goldenSpecs() {
    std::vector<RuleSpec> out;
    for (int mask=1;mask<16;++mask) {           // точные: все непустые подмножества алфавита
        std::vector<int> ids;
        for (int i=0;i<4;++i) if (mask&(1<<i)) ids.push_back(kGoldenAlphabet[i]);
        for (int through:{30,50}) out.push_back({ids,true,false,through});
    }
    for (int a=0;a<4;++a) for (int b=a;b<4;++b)   // неточные: мультимножества 2-4, с noDup и без
        for (int through:{30,50})
            for (bool noDup:{false,true}) {
                out.push_back({{kGoldenAlphabet[a],kGoldenAlphabet[b]},false,noDup,through});
                for (int c=b;c<4;++c) {
                    out.push_back({{kGoldenAlphabet[a],kGoldenAlphabet[b],kGoldenAlphabet[c]},false,noDup,through});
                    for (int d=c;d<4;++d)
                        out.push_back({{kGoldenAlphabet[a],kGoldenAlphabet[b],kGoldenAlphabet[c],kGoldenAlphabet[d]},false,noDup,through});
                }
            }
    return out;
}

unsigned long long goldenDigest() {
    unsigned long long digest=14695981039346656037ULL;
    for (const RuleSpec& spec:goldenSpecs()) {
        roller::Rules rules;
        rules.excluded.clear();
        if (spec.exact) rules.addRule(spec.ids,spec.through,true,false);
        else rules.addRule(spec.ids,spec.through,false,spec.noDup);
        for (int a=0;a<4;++a) for (int b=0;b<4;++b) for (int c=0;c<4;++c) for (int d=0;d<4;++d) {
            const roller::Legacy values{kGoldenAlphabet[a],kGoldenAlphabet[b],kGoldenAlphabet[c],kGoldenAlphabet[d]};
            for (int e=-1;e<=51;++e) {
                if (e>=0 && e<24) continue;      // те же эффекты, что в одноразовой программе: -1, 24, 25..51
                const int value=static_cast<int>(rules.decide(values,e));
                digest=(digest^static_cast<unsigned long long>(value))*1099511628211ULL;
            }
        }
    }
    return digest;
}

void testGoldenDigest() {
    check(goldenDigest()==kGoldenDigest,"решения кора совпадают с golden-дайджестом, снятым до слияния правил");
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
                auto rules=rulesWithoutExcluded();
                check(rules.addRule({Gold,Silver},through,false,noDup!=0),
                      std::string("правило {Gold,Silver} до ")+std::to_string(through)+"% добавлено"
                      +(noDup?", без дублей":""));
                for (int effect:kThresholds) {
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

// Оракул, записанный руками из требования, а не выведенный из кода:
// {индекс пояса, порог правила, эффект, ожидалось с «без дублей», ожидалось без флага}
struct Expect { int belt,through,effect,noDupRoll,plainRoll; };

const Expect kOracle[]={
    {0,30,30,false,false},  // Gold x4 — Silver нет, не рероллится ничем
    {1,30,30,false,true},   // Gold x3 + Silver: дубли есть — только обычное правило
    {2,30,30,false,true},   // Gold x2 + Silver x2
    {3,30,30,false,true},   // Gold + Silver x3
    {4,30,30,false,true},   // Gold + Silver + Ruby x2
    {5,30,30,true, true},   // Gold + Silver + Ruby + Topaz — единственный без дублей
    {6,30,30,false,true},   // Gold x2 + Silver + Ruby
    {1,50,25,false,true},   // «Все %» рероллит любой эффект, если правило сработало
    {5,50,25,true, true},
    {5,50,50,true, true},
    {1,25,30,false,false},  // эффект выше порога — стоит
    {5,25,30,false,false},
    {1,45,50,false,false},
    {5,45,50,false,false},  // правило сработало, но эффект 50% выше порога 45%
};

void testOracle() {
    for (const Expect& expect:kOracle) {
        const Belt& belt=kBelts[expect.belt];
        for (int noDup=0;noDup<2;++noDup) {
            auto rules=rulesWithoutExcluded();
            rules.addRule({Gold,Silver},expect.through,false,noDup!=0);
            const bool want=noDup?expect.noDupRoll!=0:expect.plainRoll!=0;
            const auto got=rules.decide(belt.ids,expect.effect);
            check(got==(want?roller::Roll:roller::Keep),
                  std::string("оракул: ")+belt.name+" | "+std::to_string(expect.through)+"%"
                  +(noDup?", без дублей":"")+" | эффект "+std::to_string(expect.effect)+"%"
                  +" | ожидалось "+resultName(want?roller::Roll:roller::Keep)+" получено "+resultName(got));
        }
    }
}

void testRuleShape() {
    auto rules=rulesWithoutExcluded();
    check(!rules.addRule({Gold},30),"одно Legacy неточным правилом не считается");
    check(!rules.addRule({Gold,Silver},24),"порог ниже 25% отклонён");
    check(!rules.addRule({Gold,Silver},51),"порог выше 50% отклонён");
    check(rules.addRule({Gold,Silver,Ruby},30),"тройка Legacy — правило");
    check(rules.decide({Gold,Silver,3,13},30)==roller::Keep,
          "тройка {Gold,Silver,Ruby} не срабатывает на поясе без Ruby");
    check(rules.decide({Gold,Silver,Ruby,Ruby},30)==roller::Roll,
          "тройка {Gold,Silver,Ruby} срабатывает на поясе с Ruby");
    {   // инвариант самого правила: неточное правило из одного Legacy невалидно
        roller::Rule one;
        one.ids={Gold,-1,-1,-1};
        one.size=1;
        one.through=30;
        check(!one.valid() && !roller::Rules{}.containsAll({Gold,Silver,3,13},0,one),
              "правило из одного Legacy неточным не бывает и ни на что не влияет");
    }
}

void testNoDupSpotChecks() {
    {   // пояс без дублей — под правило «без дублей» попадает
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},30,false,true);
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Roll,"plain-пояс рероллится правилом без дублей");
    }
    {   // любой пояс с дублями — не попадает, даже при «Все %»
        for (const Belt& belt:kBelts) {
            if (belt.duplicates==0) continue;
            auto rules=rulesWithoutExcluded();
            rules.addRule({Gold,Silver},50,false,true);
            check(rules.decide(belt.ids,50)==roller::Keep,
                  std::string(belt.name)+" не рероллится правилом без дублей при 50%");
        }
    }
    {   // то же сочетание без чекбокса — отдельное правило, покрывает и дубли, и plain
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},30,false,true);
        check(rules.addRule({Gold,Silver},30,false,false),"то же правило без флага дублей — отдельное правило");
        check(rules.rules.size()==2,"два правила рядом");
        check(rules.decide({Gold,Gold,Silver,Silver},30)==roller::Roll,"обычное правило берёт пояс с дублями");
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Roll,"обычное правило берёт plain-пояс");
        check(!rules.addRule({Gold,Silver},30,false,false),"дубликат правила отклонён");
    }
}

void testGroupRuleInteraction() {
    {   // точное правило (учитывает дубли по построению) + неточное правило без дублей
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},45,true);
        rules.addRule({Gold,Silver},25,false,true);
        check(rules.decide({Gold,Silver,Silver,Silver},30)==roller::Roll,"пояс {Gold,Silver} с 2 дублями рероллится точным правилом");
        check(rules.decide({Gold,Silver,Ruby,Topaz},25)==roller::Roll,"plain-пояс рероллится неточным правилом до 25%");
        check(rules.decide({Gold,Silver,Ruby,Topaz},30)==roller::Keep,"plain-пояс с эффектом 30% выше порога 25% — keep");
        check(rules.decide({Gold,Silver,Silver,Silver},50)==roller::Keep,"пояс с дублями и эффектом 50% выше порога 45% — keep");
    }
    {   // точное и неточное сработали вместе — берётся больший порог
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver,Ruby},45,true);          // состав {Gold,Silver,Ruby}, 1 дубль
        rules.addRule({Gold,Silver},25);
        check(rules.decide({Gold,Gold,Silver,Ruby},30)==roller::Roll,"пояс берёт максимум: точное 45% > неточное 25%");
        check(rules.decide({Gold,Gold,Silver,Ruby},50)==roller::Keep,"эффект выше обоих порогов — keep");
    }
    {   // неточное правило с noDup не «закрывает» точное правило с дублями
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},50,false,true);   // покрывающее правило
        rules.addRule({Gold,Silver},45,true);         // точная цель: пояс {Gold,Silver,Silver,Silver}
        check(!sales::ruleCovered(rules,rules.rules[1]),"неточное правило без дублей не покрывает точное с дублями");
        rules.rules[0].noDup=false;
        check(sales::ruleCovered(rules,rules.rules[1]),"обычное неточное правило покрывает точное с дублями");
    }
}

void testCoverageCount() {
    auto rules=rulesWithoutExcluded();
    for (const Belt& belt:kBelts) rules.addRule(uniqueIds(belt.ids),50,true);   // повторы составов отклоняются
    // уникальных составов четыре: {Gold}3 дубля, {Gold,Silver}2, {Gold,Silver,Ruby}1, {Gold,Silver,Ruby,Topaz}0
    check(rules.rules.size()==4,"четыре уникальных состава из семи поясов");
    check(sales::coverageCount(rules,sales::manualRule(50,{Gold,Silver,-1,-1},2))==3,
          "обычное правило {Gold,Silver} покрывает 3 состава");
    check(sales::coverageCount(rules,sales::manualRule(50,{Gold,Silver,-1,-1},2,true))==1,
          "правило {Gold,Silver} без дублей покрывает 1 состав");
}

void testSalesVerdicts() {
    {   // конфликт только у plain-пояса
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},30,false,true);
        const auto beltWithDups=kBelts[1];
        check(sales::saleVerdict(rules,saleOf(beltWithDups,30)).state==sales::SaleState::None,
              "продажа пояса с дублями не конфликтует с правилом без дублей");
        const auto verdict=sales::saleVerdict(rules,saleOf(kBelts[5],30));
        check(verdict.state==sales::SaleState::Conflict&&verdict.rule==0,
              "продажа plain-пояса конфликтует с правилом без дублей");
    }
    {   // эффект продажи ровно равен порогу группы — это конфликт, а не защита
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},30,true);
        const auto verdict=sales::saleVerdict(rules,saleOf(kBelts[3],30));
        check(verdict.state==sales::SaleState::Conflict&&verdict.groupRule==0,
              "продажа с эффектом ровно равным порогу точного правила — конфликт");
    }
    {   // защита: порог ниже эффекта продажи
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},45);
        check(sales::saleVerdict(rules,saleOf(kBelts[2],50)).state==sales::SaleState::Protected,
              "продажа с эффектом 50% под правилом до 45% — защита");
    }
    {   // понижение и удаление правил по продаже
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},45,false,true);
        rules.addRule({Gold,Silver},45);
        rules.addRule({Gold,Silver},45,true);
        check(sales::lowerRulesForSale(rules,saleOf(kBelts[1],40))==1,
              "продажа понижает только неточные правила");
        check(rules.rules[0].through==45&&rules.rules[1].through==39&&rules.rules[2].through==45,
              "noDup-правило и точное правило не тронуты, обычное понижено до 39%");
        auto drop=rulesWithoutExcluded();
        drop.addRule({Gold,Silver},45,false,true);
        check(sales::dropRulesForSale(drop,saleOf(kBelts[5],50))==1&&drop.rules.empty(),
              "продажа plain-пояса убирает noDup-правило");
        auto keep=rulesWithoutExcluded();
        keep.addRule({Gold,Silver},45,false,true);
        check(sales::dropRulesForSale(keep,saleOf(kBelts[3],50))==0&&!keep.rules.empty(),
              "продажа пояса с дублями не убирает noDup-правило");
    }
}

void testUnifiedRuleModel() {
    {   // повторы id в неточном правиле требуют двух слотов
        roller::Rules rules;
        check(rules.addRule({13,13},30),"правило с повторами id добавляется");
        check(rules.decide({13,3,7,12},30)==roller::Keep,"одно Sulphur не подходит");
        check(rules.decide({13,13,3,7},30)==roller::Roll,"два Sulphur подходят");
    }
    {   // точное правило из одного Legacy
        roller::Rules rules;
        check(rules.addRule({5},30,true),"точное правило из одного Legacy допустимо");
        check(rules.decide({5,5,5,5},30)==roller::Roll,"совпадает только с четырьмя одинаковыми");
        check(rules.decide({5,5,5,11},30)==roller::Keep,"добавление лишний Legacy ломает совпадение");
    }
    {   // точное правило не принимает лишний состав
        roller::Rules rules;
        rules.excluded.clear();   // иначе Ruby/Topaz рероллится как всегда исключаемые
        rules.addRule({5,11},30,true);
        check(rules.decide({5,11,5,11},30)==roller::Roll,"ровно этот состав подходит");
        check(rules.decide({5,11,9,14},30)==roller::Keep,"лишний Legacy — не подходит");
    }
    {   // границы и дедупликация
        roller::Rules rules;
        check(!rules.addRule({5},30),"одно Legacy без точного правила отклоняется");
        check(!rules.addRule({5,11},24),"порог 24 отклоняется");
        check(!rules.addRule({5,11},51),"порог 51 отклоняется");
        check(!rules.addRule({5,11},30,true,true),"noDup вместе с точным правилом отклоняется");
        rules.addRule({5,11},30,false,false);
        check(!rules.addRule({5,11},40,false,false),"дубликат отклоняется и при другом пороге");
        check(rules.addRule({5,11},30,false,true),"то же с noDup — отдельное правило");
        check(rules.addRule({5,11},30,true,false),"то же точное — отдельное правило");
        check(rules.rules.size()==3,"три правила рядом");
    }
    {   // ключ правила не зависит от порога и различает exact и noDup
        roller::Rules rules;
        rules.addRule({5,11},30,false,false);
        rules.addRule({5,11},45,true,false);
        rules.addRule({5,11},30,false,true);
        check(roller::keyOf(rules.rules[0])==roller::keyOf(rules.rules[0]),"ключ совпадает сам с собой");
        check(!(roller::keyOf(rules.rules[0])==roller::keyOf(rules.rules[1])),"неточное и точное с тем же составом различаются");
        check(!(roller::keyOf(rules.rules[0])==roller::keyOf(rules.rules[2])),"состав и состав без дублей различаются");
        rules.rules[0].through=49;
        check(roller::keyOf(rules.rules[0])==roller::RuleKey{{5,11,-1,-1},2,false,false},"порог не входит в ключ");
    }
    {   // фильтр по дублям: состав с повторами и «без дублей» невыполним, но виден в «Все правила»
        roller::Rules rules;
        rules.addRule({5,5},30,false,true);
        check(!roller::coversDuplicates(rules.rules[0],0),"невыполнимое правило не покрывает ни один пояс");
        check(!roller::matchesDupFilter(rules.rules[0],2),"и не показывается фильтром «без дублей»");
        check(roller::matchesDupFilter(rules.rules[0],0),"но видно в «Все правила», чтобы его удалить");
    }
    {   // сравнение с готовой группой эквивалентно полному matches
        roller::Rules rules;
        rules.addRule({5,11},30,true);
        const roller::Legacy belt{11,5,11,5};
        const auto group=roller::groupOf(belt);
        check(group && rules.matchesGroup(*group,rules.rules[0]),"matchesGroup совпадает с expectations");
        check(rules.matches(belt,rules.rules[0]),"полный matches согласован");
        const roller::Legacy other{5,11,5,3};   // третий distinct Legacy — состав уже не тот
        const auto otherGroup=roller::groupOf(other);
        check(otherGroup && !rules.matchesGroup(*otherGroup,rules.rules[0]),"другой состав не совпадает");
        check(otherGroup && !rules.matches(other,rules.rules[0]),"и полный matches согласован");
        const roller::Legacy sameBelt{5,5,5,11};   // {5,5,5,11} — тот же состав с двумя дублями
        const auto sameGroup=roller::groupOf(sameBelt);
        check(sameGroup && rules.matchesGroup(*sameGroup,rules.rules[0]),"тот же состав с другими дублями подходит");
        check(!rules.matchesGroup(*group,roller::Rule{{5,11,-1,-1},2,false,false}),"matchesGroup отвергает неточное правило");
    }
    {   // число дублей: у точного — 4-size, у неточного — соседние повторы
        roller::Rules rules;
        rules.addRule({5,11},30,true);
        rules.addRule({5,5,11},30);
        check(roller::duplicatesOf(rules.rules[0])==2,"точное {5,11} означает 2 дубля");
        check(roller::duplicatesOf(rules.rules[1])==1,"неточное {5,5,11} имеет один повтор");
    }
    {   // краевые эффекты
        roller::Rules high; high.addRule({5,11},50);
        check(high.decide({5,11,3,7},-1)==roller::Roll,"порог 50 рероллит даже при неизвестном эффекте");
        roller::Rules low; low.addRule({5,11},30);
        check(low.decide({5,11,3,7},-1)==roller::Unknown,"порог 30 при неизвестном эффекте — Unknown");
    }
}

bool parseJournal(const std::string& text,journal::LoadResult& out,std::string& error) {
    error.clear();
    return journal::parse(text,out,error);
}

void testJournal() {
    {   // round-trip v2: правила переживают запись и чтение
        roller::Rules source;
        source.excluded={9,10};
        source.addRule({5,11},40,true);
        source.addRule({5,11,9,14},50,true);
        source.addRule({5,11},30);
        source.addRule({5,11},30,false,true);
        journal::LoadResult loaded;
        std::string error;
        check(parseJournal(journal::serialize(source),loaded,error),"журнал читается после записи");
        check(error.empty(),"ошибки при разборе нет");
        check(!loaded.legacy,"свежая запись не помечена как требующая миграции");
        check(loaded.rules.excluded==source.excluded,"исключения совпали");
        check(loaded.rules.rules.size()==source.rules.size(),"число правил совпало");
        for (size_t i=0;i<source.rules.size();++i)
            check(loaded.rules.rules[i]==source.rules[i],"правило совпало после round-trip, index "+std::to_string(i));
    }
    {   // заголовок
        journal::LoadResult loaded; std::string error;
        check(!parseJournal("",loaded,error),"пустой текст отклоняется");
        check(!parseJournal("MagebloodRoller journal 0\nexcluded\t9\n",loaded,error),"чужой заголовок отклоняется");
    }
    {   // пороги
        journal::LoadResult loaded; std::string error;
        check(!parseJournal("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t24\n",loaded,error),"порог 24 отклоняется");
        check(!parseJournal("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t51\n",loaded,error),"порог 51 отклоняется");
        check(parseJournal("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t25\n",loaded,error),"порог 25 принимается");
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,11\t24\t0\t0\n",loaded,error),"в v2 порог 24 отклоняется");
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,11\t50\t0\t2\n",loaded,error),"в v2 флаг вне 0/1 отклоняется");
    }
    {   // excluded ровно один
        journal::LoadResult loaded; std::string error;
        check(!parseJournal("MagebloodRoller journal 1\nexcluded\t9\nexcluded\t10\n",loaded,error),"вторая строка excluded отклоняется");
        check(parseJournal("MagebloodRoller journal 1\nexcluded\t\n",loaded,error),"пустой список исключений принимается");
        check(!parseJournal("MagebloodRoller journal 2\ngroup\t5,11\n",loaded,error),"журнал без строки excluded отклоняется");
    }
    {   // неизвестный тип строки: v1 пропускает молча, v2 отклоняет
        journal::LoadResult loaded; std::string error;
        check(parseJournal("MagebloodRoller journal 1\nexcluded\t9\nmystery\t1,2\n",loaded,error),"v1 пропускает неизвестную строку");
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\nmystery\t1\n",loaded,error),"v2 отклоняет неизвестную строку");
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\ngroup\t5,11\n",loaded,error),"строка v1 под заголовком v2 отклоняется");
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,11\t30\t0\n",loaded,error),"строка правила не из пяти полей отклоняется");
    }
    {   // повтор id в точном правиле — повреждение, а не нормализация
        journal::LoadResult loaded; std::string error;
        check(!parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,5\t30\t1\t0\n",loaded,error),"повтор id в точном правиле отклоняется");
        check(parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,5\t30\t0\t0\n",loaded,error),"повтор id в неточном правиле принимается");
    }
    {   // миграция: v1 и эквивалентный v2 дают одни и те же правила
        const std::string v1="MagebloodRoller journal 1\n"
            "excluded\t9\n"
            "group\t5,9,11,14\n"
            "group\t13\n"
            "group\t11,5\n"
            "combo\t5,11\t30\n"
            "combo\t13,13\t40\t1\n";
        const std::string v2="MagebloodRoller journal 2\n"
            "excluded\t9\n"
            "rule\t5,9,11,14\t50\t1\t0\n"
            "rule\t13\t50\t1\t0\n"
            "rule\t5,11\t50\t1\t0\n"
            "rule\t5,11\t30\t0\t0\n"
            "rule\t13,13\t40\t0\t1\n";
        journal::LoadResult fromV1,fromV2;
        std::string error;
        check(parseJournal(v1,fromV1,error),"журнал v1 читается");
        check(error.empty(),"ошибок при чтении v1 нет");
        check(fromV1.legacy,"журнал v1 помечен как требующий миграции");
        check(parseJournal(v2,fromV2,error),"журнал v2 читается");
        check(!fromV2.legacy,"журнал v2 не требует миграции");
        check(fromV1.rules.excluded==fromV2.rules.excluded,"исключения v1 и v2 совпали");
        check(fromV1.rules.rules==fromV2.rules.rules,"правила v1 и v2 совпали");
        // перезапись всегда v3: те же пять правил с нулевым changed, текст детерминирован
        const std::string v3="MagebloodRoller journal 3\n"
            "excluded\t9\n"
            "rule\t5,9,11,14\t50\t1\t0\t0\n"
            "rule\t13\t50\t1\t0\t0\n"
            "rule\t5,11\t50\t1\t0\t0\n"
            "rule\t5,11\t30\t0\t0\t0\n"
            "rule\t13,13\t40\t0\t1\t0\n";
        check(journal::serialize(fromV1.rules)==v3,"перезапись v1 даёт ровно ожидаемый v3-текст");
        check(journal::serialize(fromV2.rules)==v3,"перезапись v2 даёт тот же v3-текст");
    }
    {   // перестановка id внутри строки не создаёт новое правило
        journal::LoadResult a,b; std::string error;
        // без проверки успеха два провалившихся разбора дали бы два пустых списка и «зелёный» тест
        check(parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t11,5\t40\t1\t0\n",a,error),"первый разбор успешен");
        check(parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,11\t40\t1\t0\n",b,error),"второй разбор успешен");
        check(a.rules.rules.size()==1 && b.rules.rules.size()==1,"в каждом разборе по одному правилу");
        check(a.rules.rules==b.rules.rules,"перестановка id канонизируется");
    }
    {   // журнал без строки excluded отклоняется и при валидных остальных строках
        journal::LoadResult loaded; std::string error;
        check(!parseJournal("MagebloodRoller journal 3\nrule\t5,11\t30\t0\t0\t0\n",loaded,error),"v3 без excluded отклоняется");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\nexcluded\t10\n",loaded,error),"вторая строка excluded отклоняется в v3");
    }
    {   // v3: колонка changed, чтение v1/v2/v3
        journal::LoadResult loaded; std::string error;
        check(parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\t1735478400\n",loaded,error),
              "v3 читается");
        check(loaded.rules.rules.size()==1 && loaded.rules.rules[0].changed==1735478400u,"changed разобран");
        check(!loaded.legacy && loaded.v3,"v3 не требует миграции");

        check(parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\n",loaded,error),
              "строка правила без changed принимается");
        check(loaded.rules.rules[0].changed==0,"без колонки changed равен нулю");
        check(loaded.v3,"пропуск changed не меняет версию журнала");

        check(parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\t4294967295\n",loaded,error),
              "changed на границе unsigned принимается");
        check(loaded.rules.rules[0].changed==4294967295u,"граничное changed сохранено");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\t4294967296\n",loaded,error),
              "changed вне unsigned отклоняется");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\tx\n",loaded,error),
              "нечисловой changed отклоняется");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\nmystery\t1\n",loaded,error),
              "v3 отклоняет неизвестную строку");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\nrule\t5,11\t30\t0\t0\t0\textra\n",loaded,error),
              "седьмое поле отклоняется");
        check(!parseJournal("MagebloodRoller journal 3\nexcluded\t9\ngroup\t5,11\n",loaded,error),
              "строка v1 под заголовком v3 отклоняется");
    }
    {   // v2 и v1 читаются, changed у всех нулевой
        journal::LoadResult a,b; std::string error;
        check(parseJournal("MagebloodRoller journal 2\nexcluded\t9\nrule\t5,11\t30\t0\t0\n",a,error),"v2 читается в 0.7.9");
        check(a.rules.rules.size()==1 && a.rules.rules[0].changed==0,"у правила из v2 changed нулевой");
        check(!a.legacy && !a.v3,"v2 не помечен как v1 и не как v3");
        check(parseJournal("MagebloodRoller journal 1\nexcluded\t9\ncombo\t5,11\t30\n",b,error),"v1 читается в 0.7.9");
        check(b.legacy,"v1 помечен как требующий копии");
        check(!b.v3,"v1 не помечен как v3");
    }
    {   // перезапись всегда v3
        roller::Rules rules;
        rules.addRule({5,11},30,false,false);
        const std::string text=journal::serialize(rules);
        check(text.starts_with("MagebloodRoller journal 3\n"),"запись всегда v3");
        check(text.find("rule\t5,11\t30\t0\t0\t0\n")!=std::string::npos,"новая строка заканчивается нулевым changed");
    }
}

struct FakeSale { std::string owner,currency; double amount=0,base=0; std::string time; };

// Метка изменения переживает запись: иначе колонка «Изменено» всегда пустая, а тесты молчат.
void testStampRoundTrip() {
    roller::Rules rules;
    rules.addRule({5,11},30,false,false);
    rules.addRule({5,11,13},40,true,false);
    rules.rules[0].changed=1735478400u;
    rules.rules[1].changed=4294967295u;
    journal::LoadResult loaded; std::string error;
    check(parseJournal(journal::serialize(rules),loaded,error),"журнал с метками читается");
    check(loaded.rules.rules.size()==2,"оба правила на месте");
    check(loaded.rules.rules[0].changed==1735478400u,"первая метка пережила запись");
    check(loaded.rules.rules[1].changed==4294967295u,"метка у границы unsigned пережила запись");
    // ключ правила от метки не зависит: иначе вердикты продаж поехали бы после любой правки
    roller::Rules same;
    same.addRule({5,11},30,false,false);
    check(roller::keyOf(same.rules[0])==roller::keyOf(rules.rules[0]),"keyOf не видит метку изменения");
}

void testAutoFixKeepsStamp() {
    history::Sale sale;
    sale.key="k"; sale.time="2026-12-28T00:00:00Z"; sale.amount=100; sale.currency="divine";
    sale.effect=35; sale.legacy={5,11,3,7}; sale.hasLegacy=true; sale.base=0;
    roller::Rules rules;
    rules.addRule({5,11},40,false,false);
    rules.rules[0].changed=100;
    check(sales::lowerRulesForSale(rules,sale)==1,"порог понижен по продаже");
    check(rules.rules[0].through==34,"порог стал effect-1");
    check(rules.rules[0].changed==100,"авто-правка не штампует метку изменения");
}

void testExcludedBeatsKeepingRule() {
    // правило само по себе оставляет пояс; реролл возможен только из-за исключённого Legacy
    roller::Rules rules;
    rules.excluded={};
    rules.addRule({5,11},30,false,false);
    check(rules.decide({5,11,3,13},40)==roller::Keep,"без исключений пояс стоит");
    rules.excluded={3};
    check(rules.decide({5,11,3,13},40)==roller::Roll,"исключённый Legacy рероллит пояс, который правило оставило бы");
}

void testSummary() {
    // история трейда отдаёт валюту строкой «divine»; «Div» — то же divine в другом написании
    check(sales::isDivine("divine") && sales::isDivine("Divine") && sales::isDivine("Div"),"divine узнаётся в любом написании");
    check(!sales::isDivine("chaos") && !sales::isDivine("") && !sales::isDivine("exalted"),"прочие валюты и пустая — не divine");
    std::vector<FakeSale> sales={
        {"u1","divine",240.8,164},   // +76.8
        {"u1","divine",36,0},        // без базы — в сумму не входит
        {"u1","Chaos",500,100},      // не divine — в сумму не входит и «без базы» не считается
        {"u2","Div",10,30},          // -20
        {"","divine",100,40},        // +60, «без аккаунта»
        {"u3","chaos",10,0},         // не divine и без базы — «без базы» не считается
    };
    auto rows=sales::summarize(sales);
    check(rows.size()==4,"четыре владельца");
    // 240.8-164 в double даёт 76.79999999999998: сравниваем с допуском, а не побитово
    const auto closeTo=[](double a,double b){ return std::abs(a-b)<1e-9; };
    check(rows[0].owner=="u1" && rows[0].sales==3 && closeTo(rows[0].profit,76.8) && rows[0].noBase==1 && rows[0].priced==1,
          "u1: три продажи, профит только по divine с базой, одна без базы");
    check(rows[1].owner=="u2" && closeTo(rows[1].profit,-20),"u2: отрицательный профит");
    check(rows[2].owner=="u3" && rows[2].sales==1 && rows[2].noBase==0 && rows[2].priced==0 && closeTo(rows[2].profit,0),
          "продажа не в divine не считается ни профитом, ни «без базы»");
    check(rows[3].owner=="","пустой владелец последним");
    check(closeTo(rows[3].profit,60),"«без аккаунта» считает профит от базы");

    FakeSale known;
    sales::fillKnown(known,sales[0]);
    check(known.owner=="u1" && known.base==164,"fillKnown дополняет пустые поля");
    FakeSale full; full.owner="u9"; full.base=5;
    sales::fillKnown(full,sales[0]);
    check(full.owner=="u9" && full.base==5,"fillKnown не затирает известные поля");

    check(sales::summarize(std::vector<FakeSale>{}).empty(),"пустой список даёт пустую сводку");
}

static_assert(roller::paletteUsable(),"палитра Legacy: все 14 цветов различны и в диапазоне 24 бит");
static_assert(roller::rgbOf(5)==0xFFCD3Cu,"rgbOf отдаёт цвет по id (Gold=5)");
static_assert(roller::rgbOf(999)==0,"rgbOf отдаёт ноль для неизвестного id");

void testRuleOrder() {
    roller::Rules rules;
    for (int i=0;i<5;++i) rules.addRule({1+i,10+i},30,false,false);
    for (size_t i=0;i<rules.rules.size();++i) rules.rules[i].changed=i==1?200u:(i==3?100u:0u);
    std::vector<int> conflicts(rules.rules.size(),0),out;

    roller::orderRules(rules.rules,conflicts,roller::RuleSortByChanged,out);
    // nonzero сверху по убыванию changed, нулевые держат порядок списка
    check((out==std::vector<int>{1,3,0,2,4}),"по изменению: свежие сверху, нулевые в порядке списка");

    conflicts[2]=3; conflicts[0]=1;
    roller::orderRules(rules.rules,conflicts,roller::RuleSortByConflicts,out);
    check(out.front()==2,"по конфликтам: максимум сверху");
    check(out.back()==4,"по конфликтам: нули уходят вниз в порядке списка");
    check((out==std::vector<int>{2,0,1,3,4}),"по конфликтам: порядок выведен полностью");

    // все нулевые — порядок списка не разворачивается
    for (auto& r:rules.rules) r.changed=0;
    roller::orderRules(rules.rules,conflicts,roller::RuleSortByChanged,out);
    check((out==std::vector<int>{0,1,2,3,4}),"все changed нулевые — порядок журнала сохранён");

    // равные ненулевые метки: больший индекс выше
    rules.rules[0].changed=500; rules.rules[2].changed=500;
    roller::orderRules(rules.rules,conflicts,roller::RuleSortByChanged,out);
    check((out==std::vector<int>{2,0,1,3,4}),"при равных метках больший индекс выше");

    // индекс вне диапазона conflicts — отказ, порядок не выдаётся
    std::vector<int> shortConflicts(2,0); out.assign(9,7);
    roller::orderRules(rules.rules,shortConflicts,roller::RuleSortByConflicts,out);
    check(out.empty(),"несовпадение размеров conflicts отклоняется");
    {   // конфликты — первый ключ, метка изменения — второй: при равных конфликтах порядок по метке
        roller::Rules three;
        for (int i=0;i<3;++i) three.addRule({1+i,10+i},30,false,false);
        three.rules[0].changed=300; three.rules[1].changed=100; three.rules[2].changed=200;
        std::vector<int> same(3,2),order;
        roller::orderRules(three.rules,same,roller::RuleSortByConflicts,order);
        check((order==std::vector<int>{0,2,1}),"при равных конфликтах сортировка по метке изменения");
        // метка выше INT_MAX не должна становиться отрицательной
        three.rules[0].changed=4294967295u; three.rules[2].changed=200; three.rules[1].changed=0;
        roller::orderRules(three.rules,same,roller::RuleSortByChanged,order);
        check((order==std::vector<int>{0,2,1}),"метка у границы unsigned сортируется как беззнаковая");
    }
}

void testExcludedStillWins() {
    {   // Ruby и Topaz по умолчанию исключены: пояс с ними рероллится всегда
        auto rules=rulesWithoutExcluded();
        rules.excluded={Ruby,Topaz};
        rules.addRule({Gold,Silver},50,false,true);
        check(rules.decide({Gold,Silver,Ruby,Topaz},50)==roller::Roll,
              "исключённый Legacy рероллится независимо от правила без дублей");
    }
    {   // без исключённых Legacy тот же пояс уходит под правило и стоит при эффекте выше порога
        auto rules=rulesWithoutExcluded();
        rules.addRule({Gold,Silver},30,false,true);
        check(rules.decide({Gold,Silver,3,13},25)==roller::Roll,
              "пояс без исключённых Legacy рероллится правилом без дублей");
        check(rules.decide({Gold,Silver,3,13},35)==roller::Keep,
              "пояс без исключённых Legacy стоит при эффекте выше порога");
    }
}

// Файловые хелперы миграции: частичное чтение и отказ не должны считаться успехом.
void testJournalFiles() {
    namespace fs=std::filesystem;
    const fs::path dir=fs::path("tmp")/"jf";
    std::error_code ec;
    fs::remove_all(dir,ec);
    fs::create_directories(dir,ec);
    const auto write=[&](const fs::path& path,const std::string& text){
        std::ofstream out(path,std::ios::binary|std::ios::trunc);
        out.write(text.data(),std::streamsize(text.size()));
    };
    std::string text,error;
    error.clear();
    check(!journal::readWholeFile(dir/L"none.tsv",text,error),"отсутствующий файл — отказ с причиной");
    check(!error.empty(),"причина отказа заполнена");
    write(dir/L"a.tsv","excluded\t9,10,14\nrule\t5-11\t30\t0\t0\n");
    write(dir/L"b.tsv","excluded\t9,10,14\nrule\t5-11\t30\t0\t0\n");
    write(dir/L"c.tsv","excluded\t9,10,14\n");
    check(journal::readWholeFile(dir/L"a.tsv",text,error),"обычный файл читается");
    check(text=="excluded\t9,10,14\nrule\t5-11\t30\t0\t0\n","прочитано ровно то, что записано");
    check(journal::sameFile(dir/L"a.tsv",dir/L"b.tsv"),"одинаковые файлы равны");
    check(!journal::sameFile(dir/L"a.tsv",dir/L"c.tsv"),"разные файлы не равны");
    check(!journal::sameFile(dir/L"a.tsv",dir/L"none.tsv"),"отсутствующий файл не равен существующему");
    write(dir/L"empty.tsv","");
    check(journal::readWholeFile(dir/L"empty.tsv",text,error),"пустой файл читается");
    check(text.empty(),"пустой файл даёт пустую строку");
    check(journal::sameFile(dir/L"empty.tsv",dir/L"empty.tsv"),"два пустых файла равны");
    // файл, которого нельзя открыть как файл
    fs::create_directories(dir/L"asdir.tsv",ec);
    check(!journal::readWholeFile(dir/L"asdir.tsv",text,error),"каталог вместо файла — отказ");
    fs::remove_all(dir,ec);
}

void testLower() {
    check(history::lower("Divine Orb")=="divine orb","латиница в нижний регистр");
    check(history::lower("БЕЗ ДУБЛЕЙ")=="без дублей","кириллица в нижний регистр");
    check(history::lower("Ёлка")=="ёлка","Ё переходит в ё");
    check(history::lower("Группа · 2 дубл.")=="группа · 2 дубл.","смешанный текст и цифры");
    check(history::lower("")=="","пустая строка");
    check(history::lower("Sulphur Silver")==history::lower("sULPHUR sILVER"),"регистр не важен при разборе Legacy");
}

}  // namespace

#include "net/SalesSync.h"

void testSaleSources() {
    auto entry=history::Json::Parse(LR"({"item_id":"123","time":"2026-01-02","price":{"amount":150,"currency":"divine"},"item":{"name":"Mageblood","explicitMods":["Legacy of Gold","Legacy of Jade","Legacy of Jade","Legacy of Silver","All Mage's Legacies have 43%"]}})");
    const auto sale=history::parseSale(entry);
    const auto expected=roller::makeMageblood({5,5,7,11},43);
    check(sale && sale->mageblood()==expected,"Trade: нормализованная группа и процент");
    if (!sale) return;
    history::Sale cached;
    check(history::deserialize(history::serialize(*sale),cached) && cached.mageblood()==expected,"кэш: тот же состав");
    const auto remote=salesync::deserialize(salesync::serialize(*sale));
    check(remote && remote->mageblood()==expected,"Firebase: тот же состав");
    cached.hasLegacy=false;
    check(!cached.mageblood(),"нет распознанных Legacy — нет модели");
}

void testFirebase() {
    using namespace salesync;
    winrt::init_apartment();
    testSaleSources();
    std::string prices="\"\"",written;
    bool deny=false;
    auto send=[&](const wchar_t*,std::wstring_view method,const std::wstring& path,const std::string& data,const wchar_t*) -> Response {
        if (path.starts_with(appConfig.firebaseUsersPath+L".json?")) return {200,R"({"a":{"nick":"Sing"},"b":{"nick":"NikZip"}})"};
        if (path.starts_with(appConfig.firebaseSalesPath+L".json?")) return {200,"null"};
        if (path.starts_with(appConfig.firebasePricesPath+L".json?")) {
            if (method==L"GET") return {200,prices};
            if (deny) throw HttpError(403,"HTTP 403");
            written=data;
            return {204,{}};
        }
        throw std::runtime_error("unexpected path");
    };
    auto run=[&](double value=0) {
        Result r;
        r.account.uid="a";
        syncData(r,{}, {"2026-12-29T15:00:00Z",value},send);
        return r;
    };
    {
        auto filters=parse(pricing::baselineBody()).GetNamedObject(L"query").GetNamedObject(L"filters").GetNamedObject(L"trade_filters").GetNamedObject(L"filters");
        check(filters.HasKey(L"price") && filters.GetNamedObject(L"price").GetNamedString(L"option")==L"divine","base search requests divine listings");
    }
    {
        auto rows=pricing::Array::Parse(LR"([{"listing":{"price":{"currency":"chaos","amount":1}}},{"gone":true},{"listing":{}},{"listing":{"price":{"currency":"divine","amount":578}}}])");
        std::string details;
        check(pricing::cheapest(rows,&details)==578 && details.find("chaos")!=details.npos && details.find("gone")!=details.npos && details.find("unpriced")!=details.npos,"base diagnostics include rejected listings");
    }
    pricing::Market market;
    market.pendingLeague=market.league="Standard";
    market.pendingBase=true;
    std::promise<pricing::Reply> response;
    market.task=response.get_future();
    pricing::Reply reply;
    reply.amount=130;
    response.set_value(reply);
    market.finish(1000);
    check(market.base==130 && market.baseNext==601000 && market.freshBase,"fresh trade sample");
    check(pricing::needsMarket(false,true,false) && !pricing::needsMarket(false,false,true) && pricing::needsMarket(true,false,true),"background market independent of bag and overlay");
    market.freshBase=false;
    market.task=std::async(std::launch::async,[](){return pricing::Reply{};});
    market.task.wait();
    market.finish(601000);
    market.task={};  // future готов: деструктор blocked-wait не допускает
    check(market.base==130 && !market.freshBase && market.baseNext==661000 && !market.error.empty(),"empty result retries in one minute without replacing previous price");
    PriceQueue queue;
    queue.offer({"first",120});
    auto first=queue.take();
    queue.offer({"second",125});
    queue.ack(first.time);
    check(queue.ready && queue.take().value==125,"new price survives previous request");
    queue.ack("");
    check(!queue.ready && queue.take().time=="second","retry retains timestamp without immediate loop");
    queue.ack("second");
    check(queue.take().time.empty(),"acknowledged sample not repeated");
    auto r=run();
    check(r.error.empty() && r.nicks["b"]=="NikZip" && r.prices.empty(),"empty string prices retains nicks");
    prices="null";
    check(run().error.empty(),"missing prices allowed");
    prices="false";
    r=run();
    check(!r.error.empty() && r.nicks["a"]=="Sing","bad prices isolated");
    prices=R"({"oldUser":{"old":1},"2026-12-29T14:00:00Z":125})";
    r=run(125);
    check(r.prices.size()==1 && written.empty(),"unchanged price is not uploaded");
    deny=true;
    r=run(130);
    check(r.error.find("403")!=std::string::npos && r.nicks.size()==2 && r.prices.size()==1,"failed PATCH visible without losing data");
    deny=false;
    r=run(*market.base);
    check(!written.empty() && parse(written).GetNamedNumber(L"2026-12-29T15:00:00Z")==130 && r.prices.size()==2,"new sample saved and applied");
    written.clear();
    prices=R"({"2026-12-29T19:00:00Z":150,"invalid":900})";
    check(run(130).prices.contains("2026-12-29T15:00:00Z") && !written.empty(),"future local timestamps cannot suppress UTC upload");
    Result denied;
    int calls=0;
    syncData(denied,{history::Sale{}},{},[&](const wchar_t*,std::wstring_view method,const auto&,const std::string&,const wchar_t*) -> Response {
        if (method==L"PATCH") ++calls;
        throw HttpError(403,"denied");
    });
    check(!calls && denied.unauthorized,"failed read never uploads sales");
    {
        // коллизия имён после saleId: "a.b" и "a_b" дают один sanitized-ключ —
        // без суффикса вторая продажа молча перезаписала бы первую на сервере
        std::set<std::string> used;
        check(uniqueSaleId("a.b",used)=="a_b" && uniqueSaleId("a_b",used)=="a_b_2" && uniqueSaleId("a_b",used)=="a_b_3",
            "uniqueSaleId suffixes sanitized-key collisions");
        std::string patchBody;
        auto sendPatch=[&](const wchar_t*,std::wstring_view method,const std::wstring& path,const std::string& data,const wchar_t*) -> Response {
            if (path.starts_with(appConfig.firebaseSalesPath+L"/")) {
                check(method==L"PATCH","sales upload uses PATCH");
                patchBody=data;
                return {204,{}};
            }
            if (path.starts_with(appConfig.firebaseSalesPath+L".json?")) return {200,"null"};
            if (path.starts_with(appConfig.firebaseUsersPath+L".json?")) return {200,"null"};
            if (path.starts_with(appConfig.firebasePricesPath+L".json?")) return method==L"GET"?Response{200,"null"}:Response{204,{}};
            throw std::runtime_error("unexpected path");
        };
        history::Sale a,b;
        a.key="a.b|2026-12-29T15:00:00Z";
        b.key="a_b|2026-12-29T15:00:00Z";
        Result colliding;
        colliding.account.uid="a";
        syncData(colliding,{a,b},{},sendPatch);
        auto patch=parse(patchBody);
        check(colliding.error.empty() && patch.Size()==2 &&
                patch.HasKey(L"a_b|2026-12-29T15:00:00Z") && patch.HasKey(L"a_b|2026-12-29T15:00:00Z_2"),
            "colliding sale keys upload under distinct RTDB names");
    }
    history::Sale sale;
    sale.amount=160;
    sale.currency="divine";
    sale.time="2026-12-29T13:59:59Z";
    check(sales::baseAt(sale,r.prices)==0,"no future price");
    sale.time="2026-12-29T14:00:00Z";
    check(sales::baseAt(sale,r.prices)==125,"exact price timestamp");
    sale.time="2026-12-29T14:59:59Z";
    check(sales::summarize(std::vector{sale},r.prices).front().profit==35,"summary uses preceding price");
    sale.base=100;
    check(sales::baseAt(sale,r.prices)==100,"sale base wins");
    winrt::clear_factory_cache();
    winrt::uninit_apartment();
}

void testSaveAccountRemove() {
    auto dir=std::filesystem::temp_directory_path()/("firebase-remove-"+std::to_string(GetCurrentThreadId()));
    std::filesystem::create_directories(dir);
    bool ok=true;
    try { salesync::saveAccount(dir,{}); } catch (...) { ok=false; }
    check(ok,"saveAccount empty on missing file does not throw");
    { std::ofstream out(dir/"firebase.dp"); out << "x"; }
    try { salesync::saveAccount(dir,{}); } catch (...) { ok=false; }
    check(ok && !std::filesystem::exists(dir/"firebase.dp"),"saveAccount empty removes existing file");
    std::filesystem::remove_all(dir);
}

void testSalesCache() {
    for (auto mode:{winrt::apartment_type::single_threaded,winrt::apartment_type::multi_threaded}) {
        auto ok=[mode] {
            winrt::init_apartment(mode);
            auto dir=std::filesystem::temp_directory_path()/("sales-roundtrip-"+std::to_string(GetCurrentThreadId()));
            if (!std::filesystem::create_directory(dir)) return false;
            bool saved=false;
            try {
                history::Sale sale;
                sale.key="abc"; sale.time="2026-12-29T15:00:00Z"; sale.amount=578; sale.owner="b";
                history::saveCache(dir,{sale},{{"b","NikZip"}});
                std::string error;
                std::map<std::string,std::string> nicks;
                auto rows=history::loadCache(dir,error,&nicks);
                saved=error.empty() && rows.size()==1 && rows.front()==sale && nicks["b"]=="NikZip";
            } catch (const winrt::hresult_error& e) { std::printf("cache HRESULT: %08x\n",unsigned(e.code())); }
            std::filesystem::remove_all(dir);
            winrt::clear_factory_cache();
            winrt::uninit_apartment();
            return saved;
        }();
        check(ok,mode==winrt::apartment_type::single_threaded?"STA cache roundtrip":"MTA cache roundtrip");
    }
}

void testRouteSwitching() {
    using namespace pricing;
    Market m;
    const uint64_t t=Budget::now();
    const uint64_t ms=t*1000;
    m.configure(2,"socks5://p1:1080,socks5://p2:1081");
    check(m.pool.size()==3 && m.pool[0].empty(),"system first, then proxies");
    auto fill=[&](size_t idx) { m.store.get(m.pool[idx]).times.assign(3,t-1); };
    auto clearBudget=[&](size_t idx) { auto& b=m.store.get(m.pool[idx]); b.times.clear(); b.pause=0; };
    auto deliver=[&](Reply r) {
        std::promise<Reply> p;
        m.task=p.get_future();
        p.set_value(std::move(r));
        m.pendingRoute=m.pool[m.cursor];
        m.task.wait();
        m.finish(ms);
        m.task={};
    };
    check(m.pick(ms)==0,"starts on system route");
    fill(0);
    check(m.pick(ms)==1,"system budget full falls to proxy 1");
    fill(1);
    check(m.pick(ms)==2,"proxy 1 full falls to proxy 2");
    fill(2);
    check(m.pick(ms)==m.pool.size(),"all routes full — no dispatch");
    clearBudget(2);
    check(m.pick(ms)==2,"freed proxy 2 picked again");
    clearBudget(0);
    check(m.pick(ms)==0,"freed system route preferred again");
    {
        clearBudget(0); clearBudget(1); clearBudget(2);
        Reply rate;
        rate.rate=true;
        rate.delay=60000;
        rate.error="Трейд: HTTP 429";
        deliver(rate);
        check(m.store.get(m.pool[0]).pause>ms/1000 && m.pick(ms)==1,"429 pauses system route, next check goes to proxy 1");
        m.cursor=1;
        fill(1);
        Reply rate2;
        rate2.rate=true;
        rate2.delay=60000;
        rate2.error="Трейд: HTTP 429";
        deliver(rate2);
        check(m.pick(ms)==2,"proxy 1 rate-limited, next check goes to proxy 2");
        m.cursor=2;
        fill(2);
        Reply rate3;
        rate3.rate=true;
        rate3.delay=60000;
        rate3.error="Трейд: HTTP 429";
        deliver(rate3);
        check(m.pick(ms)==m.pool.size(),"all three rate-limited — no dispatch");
    }
    {
        clearBudget(0); clearBudget(1); clearBudget(2);
        m.health.assign(m.pool.size(),Market::Health{});
        m.cursor=0;
        fill(0);
        Reply off;
        off.offline=true;
        off.delay=30000;
        off.error="Трейд недоступен";
        deliver(off);
        check(m.health[0].retryAt>ms && m.pick(ms)==1,"offline route skipped while paused");
    }
    {
        Market m2;
        m2.configure(2,"socks5://p1:1080,socks5://p2:1081");
        const uint64_t t2=Budget::now(), ms2=t2*1000;
        auto fill2=[&](size_t idx) { m2.store.get(m2.pool[idx]).times.assign(3,t2-1); };
        auto deliver2=[&](Reply r) {
            std::promise<Reply> p;
            m2.task=p.get_future();
            p.set_value(std::move(r));
            m2.pendingRoute=m2.pool[m2.cursor];
            m2.task.wait();
            m2.finish(ms2);
            m2.task={};
        };
        Reply err;
        err.error="Трейд: HTTP 503";
        err.delay=30000;
        deliver2(err);
        check(m2.health[0].retryAt>ms2 && m2.pick(ms2)==1,"route error backs off twice the retry interval, next check goes to proxy 1");
        check(m2.store.get(m2.pool[0]).pause<=ms2/1000,"route error does not consume budget");
        Market m3;
        m3.configure(2,"socks5://p1:1080,socks5://p2:1081");
        m3.pendingLeague=m3.league="Standard";
        m3.pendingBase=true;
        m3.store.get(m3.pool[0]).reserve();
        std::promise<Reply> p3;
        m3.task=p3.get_future();
        p3.set_value(Reply{});
        m3.pendingRoute=m3.pool[0];
        m3.task.wait();
        m3.finish(ms2);
        m3.task={};
        check(!m3.error.empty() && m3.health[0].retryAt==0 && m3.pick(ms2)==0,
            "empty base search keeps the same route (not a route failure)");
        check(m3.baseNext==ms2+(std::max)(uint64_t(appConfig.baseFallbackMs),uint64_t(4000)),
            "empty base search retries with fallback interval");
    }
    {
        Market m4;
        m4.configure(2,"socks5://p1:1080,socks5://p2:1081");
        const uint64_t t4=Budget::now();
        m4.pendingLeague=m4.league="Standard";
        std::promise<Reply> p4;
        m4.task=p4.get_future();
        Reply ok;
        ok.amount=130;
        p4.set_value(ok);
        m4.pendingRoute=m4.pool[0];
        m4.task.wait();
        m4.finish(t4*1000);
        m4.task={};
        check(m4.cache.size()==1 && m4.health[0].retryAt==0 && m4.pick(t4*1000)==0,
            "empty belt search with success stays on the route");
    }
    {
        Market m5;
        m5.configure(3,"socks5://p1:1080,socks5://p2:1081");
        const uint64_t t5=Budget::now(), ms5=t5*1000;
        m5.pendingLeague=m5.league="Standard";
        auto fill5=[&](size_t idx) { m5.store.get(m5.pool[idx]).times.assign(3,t5-1); };
        auto deliver5=[&](Reply r) {
            std::promise<Reply> p;
            m5.task=p.get_future();
            p.set_value(std::move(r));
            m5.pendingRoute=m5.pool[m5.cursor];
            m5.task.wait();
            m5.finish(ms5);
            m5.task={};
        };
        check(m5.pick(ms5)==0,"cycle mode starts at cursor");
        Reply ok;
        ok.amount=130;
        deliver5(ok);
        check(m5.cursor==1,"cycle mode advances cursor after successful belt search");
        check(m5.pick(ms5)==1,"cycle mode picks from cursor");
        fill5(1);
        Reply err;
        err.error="Трейд: HTTP 503";
        err.delay=30000;
        deliver5(err);
        check(m5.cursor==1 && m5.health[1].retryAt>ms5 && m5.pick(ms5)==2,
            "cycle mode skips error route and continues from cursor");
    }
}

void testTradeHeaders() {
    auto anonymous=pricing::tradeHeaders("");
    check(anonymous.find(L"Cookie:")==std::wstring::npos && anonymous.find(L"Accept: application/json")!=std::wstring::npos,
        "anonymous trade request carries no cookie");
    auto account=pricing::tradeHeaders("abc123XYZ");
    check(account.find(L"Cookie: POESESSID=abc123XYZ\r\n")!=std::wstring::npos,
        "account trade request carries POESESSID cookie");
}

void testMagebloodGroups() {
    using namespace roller;
    auto permutations=[](Legacy raw,Group expected) {
        do {
            check(groupOf(raw)==expected,"состав и число дублей не зависят от порядка и повторяемого Legacy");
        } while (std::next_permutation(raw.begin(),raw.end()));
    };
    permutations({1,1,1,1},{{1,-1,-1,-1},3});
    for (Legacy raw:{Legacy{1,1,1,2},Legacy{1,1,2,2},Legacy{1,2,2,2}}) permutations(raw,{{1,2,-1,-1},2});
    for (Legacy raw:{Legacy{1,1,2,3},Legacy{1,2,2,3},Legacy{1,2,3,3}}) permutations(raw,{{1,2,3,-1},1});
    permutations({1,2,3,4},{{1,2,3,4},0});
    permutations({0,0,65535,65535},{{0,65535,-1,-1},2});
    check(!groupOf({-1,2,3,4}) && !groupOf({1,2,3,65536}),"границы ID");
    check(groupOf({1,1,2,3})!=groupOf({1,1,2,4}) && groupOf({1,1,2,3})!=groupOf({1,2,3,4}),"разные группы");
}

history::Sale soldBelt(roller::Legacy raw,int effect,const char* time="2026-01-02") {
    history::Sale s;
    s.hasLegacy=true; s.legacy=raw; s.effect=effect; s.time=time;
    s.amount=150; s.currency="divine"; s.base=100;
    return s;
}

void testBestForGroup() {
    using history::bestFor;
    const roller::Legacy belt{5,5,7,11};
    std::vector sales{soldBelt({5,7,7,11},43)};
    check(bestFor(sales,belt,42)==&sales[0],"история AABC находит ABBC");
    check(!bestFor(sales,{5,5,7,12},42),"другая группа не подходит");
    sales={soldBelt({5,5,7,7},43)};
    check(bestFor(sales,{5,5,5,7},42)==&sales[0],"история AAAB находит AABB");
    sales={soldBelt(belt,49),soldBelt({5,7,11,11},41,"2026-01-01"),soldBelt({5,7,7,11},43)};
    check(bestFor(sales,belt,42)==&sales[2],"ближайший эффект, затем свежесть");
    sales={soldBelt({5,7,11,2},42,"2026-01-01"),soldBelt({2,5,7,11},25)};
    check(bestFor(sales,{2,5,7,11},42)==&sales[1],"без дублей важна дата, а не процент");
    sales={soldBelt(belt,-1)};
    check(!bestFor(sales,belt,42),"дубли без процента продажи пропускаются");
    sales={soldBelt({-1,5,7,11},42)};
    check(!bestFor(sales,{-1,5,7,11},42),"невалидные составы не совпадают");
}

void testGroupConsumers() {
    using namespace roller;
    const Legacy belt{5,5,7,11};
    const auto normal=pricing::filterFor(belt,42),exact=pricing::filterFor(belt,42,true);
    check(normal && normal->effectMin==39 && exact && exact->effectMin==42,"рынок: обычный и точный пороги");
    const auto plain=pricing::filterFor({5,7,11,2},42);
    check(plain && !plain->effectMin,"без дублей обычный поиск без порога");
    for (Legacy raw:{belt,Legacy{5,7,7,11},Legacy{11,7,5,11}}) {
        auto rules=rulesWithoutExcluded();
        rules.addRule({5,7,11},30,true);
        rules.addRule({5,7},35);
        rules.addRule({7,11},50,false,true);
        const auto sale=soldBelt(raw,35);
        const auto verdict=sales::saleVerdict(rules,sale);
        check(rules.decide(raw,35)==Roll && rules.decide(raw,36)==Keep && rules.decide(raw,-1)==roller::Unknown,"граница реролла и noDup одинаковы для группы");
        check(verdict.rule==1 && verdict.through==35 && verdict.state==sales::SaleState::Conflict,"владелец конфликта не зависит от дубля");
        check(sales::saleVerdict(rules,soldBelt(raw,30)).groupRule==0,"точный конфликт имеет приоритет");
        check(sales::lowerRulesForSale(rules,sale)==1 && rules.decide(raw,35)==Keep,"снижение порога для группы");
        check(sales::dropRulesForSale(rules,sale)==1 && rules.decide(raw,30)==Roll,"точное правило сохранено");
        rules.rules.front().through=50;
        check(rules.decide(raw,-1)==Roll && !sales::saleVerdict(rules,soldBelt(raw,-1)).valid,"неизвестный процент: разные требования к продаже и рероллу");
        rules.rules.clear(); rules.toggle(7);
        check(rules.decide(raw,50)==Roll && sales::saleVerdict(rules,sale).state==sales::SaleState::Conflict,"исключённый Legacy");
        const pricing::Listing offers[]={{raw,42,1,"L","divine",150,true}};
        for (auto expected:{normal,exact}) {
            if (!expected) continue;
            const auto f=pricing::filterFor(raw,42,expected->exact);
            check(f==expected && pricing::tradeBody(*f)==pricing::tradeBody(*expected),"одинаковый запрос Trade");
            check(pricing::lowest(*expected,"L",offers)==150,"цена предложения для той же группы");
        }
    }
    auto legacyRule=sales::manualRule(35,{5,7,5,-1},3);
    check(!Rules{}.matches({5,7,11,12},legacyRule) && Rules{}.matches(belt,legacyRule),
          "неотсортированное правило не расширяет реролл на другие группы");
    RollReceipt receipt;
    check(!receipt.accept(1,1,belt,3,2,true,42) && !receipt.accept(2,1,{5,7,7,11},3,2,true,42) &&
          receipt.accept(3,1,{5,7,7,11},3,2,true,42),"подтверждение реролла требует стабильных сырых слотов");
}

void testSaleLabel() {
    using namespace sales;
    const roller::Legacy belt{5,5,7,11};
    std::vector sales{soldBelt({5,7,7,11},43)};
    std::map<std::string,double> prices;
    auto label=[&](roller::Result decision=roller::Keep) {
        return saleLabel(sales,prices,belt,42,decision);
    };
    check(showOverlay(false,sales) && !showOverlay(false,{}) && showOverlay(true,{}),"история видна при отключённых рыночных ценах");
    check(label()==SaleLabel{"+50/43%",110,255,140},"зелёная подпись: прибыль и процент продажи");
    check(!label(roller::Roll) && !label(roller::Unknown),"нет подписи у Roll и Unknown");
    sales[0].amount=100;
    check(label()==SaleLabel{"+0/43%",255,255,255},"белая цена при нулевой прибыли");
    sales[0].amount=90;
    check(label()==SaleLabel{"-10/43%",255,110,110},"красная подпись убытка");
    sales[0].base=0;
    check(label()==SaleLabel{"—",255,255,255},"белый прочерк без базы");
    prices={{"2026-01-01",80.75},{"2026-01-03",120}};
    check(label()==SaleLabel{"+9.25/43%",110,255,140},"дробная прибыль по базе на дату продажи");
    sales[0].currency="chaos";
    check(!label(),"не показываем прибыль в другой валюте");
    sales[0]=soldBelt({5,7,7,12},43);
    check(!label(),"нет подписи для другого состава");
    sales[0]=soldBelt({5,7,7,11},43);
    sales[0].hasLegacy=false;
    check(!label(),"не показываем нераспознанную продажу");
    sales.clear();
    check(!label(),"нет продаж — нет подписи");
}

void testRuleEditor() {
    using namespace roller;
    using Mode=RuleEditor::Mode;
    const Legacy plain{Silver,Gold,7,2}, duplicate{Silver,Gold,7,7};
    for (Mode mode:{Mode::Exact,Mode::Duplicate}) {
        for (int count=2;count<=(mode==Mode::Exact?4:3);++count) {
            RuleEditor editor;
            auto rules=rulesWithoutExcluded();
            for (int i=0;i<count;++i) editor.toggle(plain[i]);
            editor.select(mode);
            editor.through=35;
            const auto draft=editor.draft();
            const auto scenario=std::string(mode==Mode::Exact?"Точный ":"Дубль ")+std::to_string(count)+": ";
            check(editor.active()==mode && draft.valid(),scenario+"доступный режим");
            check(editor.preview(plain,draft) && editor.preview(duplicate,draft)==(mode==Mode::Duplicate),scenario+"предпросмотр состава");
            check(editor.add(rules,123),scenario+"добавление из редактора");
            if (rules.rules.empty()) continue;
            check(keyOf(rules.rules.front())==keyOf(draft) && rules.rules.front().changed==123,scenario+"сохранён показанный состав и время");
            check(rules.decide(plain,35)==Roll && rules.decide(plain,36)==Keep,scenario+"порог включительно");
            check(editor.preview(plain,draft) && rules.decide(plain,45)==Keep,scenario+"предпросмотр не фильтрует по проценту");
            check(rules.decide({Gold,Silver,3,4},30)==(count==2?Roll:Keep),scenario+"оба свободных слота");
            check(rules.decide({Gold,Silver,7,4},30)==(count<=3?Roll:Keep),scenario+"один свободный слот");
            check(rules.decide({Gold,7,2,4},30)==Keep && rules.decide({Silver,7,2,4},30)==Keep,scenario+"нужны и Silver, и Gold");
            for (Legacy raw:{duplicate,Legacy{Gold,Gold,7,Silver},Legacy{Silver,Silver,7,Gold}})
                check(rules.decide(raw,35)==(mode==Mode::Duplicate?Roll:Keep),scenario+"дубль любого Legacy");
            check(!editor.draft().valid() && editor.through==35,scenario+"очистка выбора с сохранением порога");
            editor.toggle(Gold); editor.toggle(Silver);
            check(editor.active()==Mode::Exact,scenario+"после добавления выбран Точный");
        }
    }
}

void testEditorExclusions() {
    using namespace roller;
    RuleEditor editor;
    Rules rules;
    const Legacy plain{Silver,Gold,7,2}, duplicate{Gold,Gold,7,Silver};
    editor.toggle(Silver); editor.toggle(Gold); editor.through=35;
    check(editor.add(rules,123),"редактор: Точный Silver + Gold до 35%");
    editor.toggle(7);
    const auto draft=editor.draft();
    check(editor.isExcluded(rules,Ruby) && !editor.isExcluded(rules,Gold),"Всегда исключать: редактор читает текущие правила");
    check(editor.setExcluded(rules,Gold,true) && editor.isExcluded(rules,Gold),"Всегда исключать: включение Gold");
    check(!editor.setExcluded(rules,Gold,true) && editor.isExcluded(rules,Gold),"повторная установка не снимает галочку");
    check(rules.decide(plain,50)==Roll && rules.decide(duplicate,50)==Roll && rules.decide({Gold,1,2,3},25)==Roll,
          "Gold исключается вне зависимости от порога, дублей и наличия Silver");
    check(rules.decide({Silver,1,2,3},25)==Keep,"без Gold исключение не действует");
    const auto sale=soldBelt(plain,50);
    check(sales::saleVerdict(rules,sale).state==sales::SaleState::Conflict,"включение Gold создаёт конфликт продажи");
    journal::LoadResult loaded;
    std::string error;
    check(journal::parse(journal::serialize(rules),loaded,error) && editor.isExcluded(loaded.rules,Gold),"галочка Gold восстанавливается из журнала");
    check(editor.setExcluded(rules,Gold,false) && !editor.isExcluded(rules,Gold) && editor.isExcluded(rules,Ruby),"снятие Gold не затрагивает Ruby");
    check(rules.decide(plain,35)==Roll && rules.decide(plain,36)==Keep && rules.decide(duplicate,35)==Keep,
          "снятие Gold возвращает Точный Silver + Gold до 35% без дублей");
    check(sales::saleVerdict(rules,sale).state==sales::SaleState::Protected,"снятие Gold убирает конфликт продажи");
    check(editor.draft()==draft && rules.rules.size()==1,"исключения не меняют черновик и список комбинаций");
}

void testRuleEditorTransitions() {
    using namespace roller;
    using Mode=RuleEditor::Mode;
    RuleEditor editor;
    auto rules=rulesWithoutExcluded();
    check(!editor.add(rules,1) && editor.through==30,"пустой редактор не добавляет правило");
    editor.toggle(Silver);
    check(!editor.add(rules,1) && !editor.available(Mode::Duplicate) && !editor.available(Mode::Exact),"для конструктора комбинаций одного Legacy недостаточно");
    editor.toggle(Gold); editor.toggle(7); editor.select(Mode::Duplicate);
    editor.toggle(2); editor.toggle(3);
    check(!editor.picked(3) && !editor.available(Mode::Duplicate) && editor.draft().exact,"четвёртый Legacy оставляет только Точный, пятый недоступен");
    editor.toggle(2);
    check(editor.active()==Mode::Duplicate,"снятие четвёртого возвращает выбранный Дубль");
    editor.toggle(7); editor.select(Mode::Exact);
    editor.through=25;
    check(editor.add(rules,10) && rules.decide({Silver,Gold,7,2},25)==Roll && rules.decide({Silver,Gold,7,2},26)==Keep,"нижний порог");
    editor.toggle(Gold); editor.toggle(Silver); editor.through=50;
    check(!editor.add(rules,20) && rules.rules.size()==1 && rules.rules.front().changed==10 && editor.picked(Gold) && editor.picked(Silver),"повтор в другом порядке не меняет правило и выбор");
    editor.select(Mode::Duplicate);
    check(editor.add(rules,30) && rules.rules.size()==2 && rules.decide({Gold,Gold,Silver,Silver},50)==Roll,"тот же состав в режиме Дубль и верхний порог");
}

int main() {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    try { testSalesCache(); testFirebase(); testSaveAccountRemove(); testRouteSwitching(); testTradeHeaders(); }
    catch (const winrt::hresult_error& e) { std::printf("HRESULT %08x %s\n",unsigned(e.code()),winrt::to_string(e.message()).c_str()); return 1; }
    catch (const std::exception& e) { std::printf("%s\n",e.what()); return 1; }
    testRuleEditor();
    testRuleEditorTransitions();
    testEditorExclusions();
    testMagebloodGroups();
    testBestForGroup();
    testGroupConsumers();
    testSaleLabel();
    testGoldenDigest();
    testBeltTable();
    testDecideMatrix();
    testOracle();
    testRuleShape();
    testNoDupSpotChecks();
    testGroupRuleInteraction();
    testCoverageCount();
    testSalesVerdicts();
    testUnifiedRuleModel();
    testExcludedStillWins();
    testRuleOrder();
    testSummary();
    testStampRoundTrip();
    testAutoFixKeepsStamp();
    testExcludedBeatsKeepingRule();
    testJournal();
    testJournalFiles();
    testLower();
    std::printf("%d проверок, %d провалов\n",checks,failures);
    return failures==0?0:1;
}
