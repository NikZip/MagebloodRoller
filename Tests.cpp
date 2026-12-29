// Поведенческие тесты логики без UI. Сборка и запуск: tests.cmd
// Пояса и пороги — из реальных сценариев редактирования правил «без дублей».
#include "Journal.h"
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

std::vector<int> uniqueIds(const roller::Legacy& values) {
    auto sorted=roller::combination(values);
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
    {   // ключ правила не зависит от порога и различает exact
        roller::Rules rules;
        rules.addRule({5,11},30,false,false);
        rules.addRule({5,11},45,true,false);
        check(roller::keyOf(rules.rules[0])==roller::keyOf(rules.rules[0]),"ключ совпадает сам с собой");
        check(!(roller::keyOf(rules.rules[0])==roller::keyOf(rules.rules[1])),"неточное и точное с тем же составом различаются");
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

void testJournal() {
    {   // round-trip: правила переживают запись и чтение
        roller::Rules source;
        source.excluded={9,10};
        source.addRule({5,11},40,true);
        source.addRule({5,11,9,14},50,true);
        source.addRule({5,11},30);
        source.addRule({5,11},30,false,true);
        roller::Rules loaded;
        std::string error;
        check(journal::parse(journal::serialize(source),loaded,error),"журнал читается после записи");
        check(error.empty(),"ошибки при разборе нет");
        check(loaded.excluded==source.excluded,"исключения совпали");
        check(loaded.rules.size()==source.rules.size(),"число правил совпало");
        for (size_t i=0;i<source.rules.size();++i)
            check(loaded.rules[i]==source.rules[i],"правило совпало после round-trip, index "+std::to_string(i));
    }
    {   // заголовок
        roller::Rules loaded; std::string error;
        check(!journal::parse("",loaded,error),"пустой текст отклоняется");
        check(!journal::parse("MagebloodRoller journal 0\nexcluded\t9\n",loaded,error),"чужой заголовок отклоняется");
    }
    {   // пороги
        roller::Rules loaded; std::string error;
        check(!journal::parse("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t24\n",loaded,error),"порог 24 отклоняется");
        check(!journal::parse("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t51\n",loaded,error),"порог 51 отклоняется");
        check(journal::parse("MagebloodRoller journal 1\nexcluded\t9\ngroup\t5,11\t25\n",loaded,error),"порог 25 принимается");
    }
    {   // excluded ровно один
        roller::Rules loaded; std::string error;
        check(!journal::parse("MagebloodRoller journal 1\nexcluded\t9\nexcluded\t10\n",loaded,error),"вторая строка excluded отклоняется");
        check(journal::parse("MagebloodRoller journal 1\nexcluded\t\n",loaded,error),"пустой список исключений принимается");
    }
    {   // неизвестный тип строки сегодня пропускается молча — фиксируем поведение
        roller::Rules loaded; std::string error;
        check(journal::parse("MagebloodRoller journal 1\nexcluded\t9\nmystery\t1,2\n",loaded,error),"неизвестная строка пропускается");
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

}  // namespace

int main() {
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
    testJournal();
    std::printf("%d проверок, %d провалов\n",checks,failures);
    return failures==0?0:1;
}