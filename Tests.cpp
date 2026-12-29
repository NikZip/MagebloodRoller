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

roller::Legacy goldenShape(const std::vector<int>& ids) {
    roller::Legacy values{};
    values.fill(ids.front());
    for (int i=0;i<int(ids.size());++i) values[i]=ids[i];
    return values;
}

unsigned long long goldenDigest() {
    unsigned long long digest=14695981039346656037ULL;
    for (const RuleSpec& spec:goldenSpecs()) {
        roller::Rules rules;
        rules.excluded.clear();
        if (spec.exact) rules.excludeGroup(goldenShape(spec.ids),spec.through);
        else rules.addCombination(spec.ids,spec.through,spec.noDup);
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
                check(rules.addCombination({Gold,Silver},through,noDup!=0),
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
            rules.addCombination({Gold,Silver},expect.through,noDup!=0);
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
    check(!rules.addCombination({Gold},30),"одно Legacy правилом не считается");
    check(!rules.addCombination({Gold,Silver},24),"порог ниже 25% отклонён");
    check(!rules.addCombination({Gold,Silver},51),"порог выше 50% отклонён");
    check(rules.addCombination({Gold,Silver,Ruby},30),"тройка Legacy — правило");
    check(rules.decide({Gold,Silver,3,13},30)==roller::Keep,
          "тройка {Gold,Silver,Ruby} не срабатывает на поясе без Ruby");
    check(rules.decide({Gold,Silver,Ruby,Ruby},30)==roller::Roll,
          "тройка {Gold,Silver,Ruby} срабатывает на поясе с Ruby");
    {   // инвариант самого правила: состав меньше двух Legacy невалиден
        const roller::Combo one{30,{Gold,-1,-1,-1},1,false};
        check(!roller::Rules{}.containsAll({Gold,Silver,3,13},one,0),
              "сочетание из одного Legacy не валидно и ни на что не влияет");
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
    {   // эффект продажи ровно равен порогу группы — это конфликт, а не защита
        auto rules=rulesWithoutExcluded();
        rules.excludeGroup({Gold,Silver,Silver,Silver},30);
        const auto verdict=sales::saleVerdict(rules,saleOf(kBelts[3],30));
        check(verdict.state==sales::SaleState::Conflict&&verdict.groupRule==0,
              "продажа с эффектом ровно равным порогу группы — конфликт");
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

void testJournal() {
    {   // round-trip: правила переживают запись и чтение
        roller::Rules source;
        source.excluded={9,10};
        source.excludeGroup({5,5,11,11},40);
        source.excludeGroup({5,11,9,14},50);
        source.addCombination({5,11},30,false);
        source.addCombination({5,11},30,true);
        roller::Rules loaded;
        std::string error;
        check(journal::parse(journal::serialize(source),loaded,error),"журнал читается после записи");
        check(error.empty(),"ошибки при разборе нет");
        check(loaded.excluded==source.excluded,"исключения совпали");
        check(loaded.groups==source.groups,"группы совпали");
        check(loaded.combinations==source.combinations,"сочетания совпали");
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
    testGoldenDigest();
    testBeltTable();
    testDecideMatrix();
    testOracle();
    testRuleShape();
    testNoDupSpotChecks();
    testGroupRuleInteraction();
    testCoverageCount();
    testSalesVerdicts();
    testExcludedStillWins();
    testJournal();
    std::printf("%d проверок, %d провалов\n",checks,failures);
    return failures==0?0:1;
}