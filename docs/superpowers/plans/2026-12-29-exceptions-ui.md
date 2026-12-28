# Новый UI вкладки «Исключения» (MagebloodRoller) Implementation Plan — v2

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Перестроить вкладку «Исключения» плагина MagebloodRoller по утверждённому макету: секции в порядке «Всегда исключать → Правила → Группы → Продажи», конструктор правил с чипсами и предпросмотром, поиск и виртуальный скролл списков, bulk-операции над группами, панель продаж, согласованная с решениями роллера, — с фильтром по правилу и кнопками фикса.

**Architecture:** Новая логика — в заголовке `SalesRules.h` (namespace `sales`), все функции `constexpr` и покрытые compile-time тестами `static_assert` (как в `Roll.h`). UI-правки ограничены секцией «Исключения» в `MagebloodRoller.cpp` и её состоянием. Модель `roller::Rules`, формат `journal.tsv` v1 и `decide()` не меняются. Источник продаж — существующий `historySales`; сетевого кода нет.

**Tech Stack:** C++20 (MSVC, `build.cmd`), Dear ImGui 1.93.0 (`sdk/POEFixer/imgui`: tables, `ImGuiListClipper`), существующие `Roll.h`, `TradeHistory.h`.

**Spec:** `tmp/ui-mockups/fixer-menu.html` (утверждён 2026-12-29) + фидбек: (1) заголовок «Всегда исключать» над чекбоксами; (2) в конструкторе нет условия дублей — «содержит ids» покрывает все пояса с этой парой; (3) правила: поиск + скроллируемая область; (4) клик по «зароллит продажи: N» переключает панель продаж на вкладку конфликтов с фильтром этим правилом; чекбокс «Скрывать покрытыми правилами» (default ON). `tmp/` не в git — семантика продублирована здесь. Отклонение от макета, согласованное с контрактом `Roll.h`: правило требует 2–4 Legacy (в макете встречалось правило из одного — в реальную модель не переносим); демо-данные макета не используются.

## Global Constraints

- C++20, сборка только `build.cmd` (cl.exe, `/std:c++20 /utf-8`); новых зависимостей нет.
- Строки UI — на русском; пороги 25..50, 50 отображается как «Все %» (виджет `threshold()`, MagebloodRoller.cpp:549; общий hidden id `##through` — все вызовы обёртывать в `PushID` строки).
- Формат `journal.tsv` («MagebloodRoller journal 1») не менять; любое изменение правил завершается `saveJournal()` (только при фактическом изменении).
- `roller::decide()`, `Roll.h` и парсер журнала не менять; все `static_assert` из `Roll.h` остаются зелёными (падает компиляция = проваленный тест).
- Новый UI внутри `ImGui::BeginDisabled(!idle)`.
- Новые файлы: только `SalesRules.h`. UI-правки: только `BeginTabItem("Исключения")` (MagebloodRoller.cpp:1194-1291) и состояние рядом.
- Продажи: существующий `historySales` (`history::Sale`: `legacy`, `hasLegacy`, `effect`, `charms`, `amount`, `currency`, `time`, TradeHistory.h:17-27). В панель попадают только продажи, прошедшие валидацию `saleVerdict` (Task 1).
- **Единый источник истины — `saleVerdict`.** Счётчики и панель продаж используют один и тот же прогон `saleVerdicts`; никаких параллельных подсчётов.
- Semver конфликта: `rule` = индекс **combo** с максимальным `through` среди совпавших; при равенстве — первый в исходном порядке `rules.combinations`; конфликты из-за always-excluded → `rule=-1`; группа-причина хранится отдельно в `SaleVerdict::groupRule` (индекс в `rules.groups`, -1 если нет).

## Search-first / Reuse

- Локальные доказательства: `Roll.h` (`Rules`, `Combo`, `GroupRule`, `decide`, `containsAll`, `groupOf`, `addCombination`, `excludeGroup`, `knownLegacy`), `TradeHistory.h` (`Sale`, `history::lower`), `MagebloodRoller.cpp` (`ruleOrder` 117, `describe*` 96-108, `threshold` 549, `saveJournal` 590, `historySales`), `imgui.h` (tables 2117, `ImGuiListClipper` 2935 — глобальный, `Begin(int)`/`Step()`).
- Внешние варианты: не нужны. ImGui 1.93.0 уже содержит tables и ListClipper; внешние библиотеки не добавлять.
- Решение: новая логика — чистый constexpr-заголовок `SalesRules.h` в духе `Roll.h`; UI — стандартные виджеты ImGui без кастомных.
- Не проверено: интерактивное поведение в Fixer (проверяется вручную в Tasks 2-6).

## Review Focus

- Продажа с `!hasLegacy`, `effect` вне 25..50 или невалидным `legacy` (`groupOf` → nullopt): `valid=false`, `state=None`, в панель не попадает, фиксы возвращают 0. Валидная продажа без применимых правил → `valid=true, None`, попадает во «Оставит».
- Атрибуция конфликта: если точная группа сама конфликтует (`gThrough>=effect`), причина — группа (`rule=-1`, `groupRule=idx`), даже при большем through у combo; combo-причина — только когда `gThrough<effect<=cThrough`; при равных порогах приоритет группы.
- Кнопки фикса не предлагаются always-excluded конфликтам; обе операции возвращают 0 без изменений журнала для невалидных и always-excluded продаж.
- Вердикты кадра вычисляются до мутаций: решений по устаревшим вердиктам в этом же кадре не принимать (фиксы = мутация + `saveJournal()`, статус обновится в следующем кадре).
- Продажа с always-excluded Legacy: `state=Conflict`, `rule=-1`, без кнопок фикса.
- Конфликт только от точной группы (`groupRule>=0`, `rule=-1` или combo с меньшим through): кнопка «Роллить только до E-1%» НЕ обещает защиту — показывать «Изменить правило группы» (фокус на группе), а не combo-фикс.
- Combo с `through=50`: конфликт при любом effect; фикс lowering ставит `min(E-1,49)` и даёт `Protected` даже при `E=50` (49<50).
- `effect=25` через `min(E-1,49)=24` → порог ниже нижнего допустимого 25 → lowering невозможён, доступна только «Удалить правила состава»; после удаления — `None`.
- Пересечение двух правил: одна продажа → один победивший `rule`; `ruleSaleCount(i)` == число продаж с `state=Conflict && rule==i` из того же прогона вердиктов.
- Клик по «зароллит продажи: N» ставит фильтр по ключу `(ids,size)` (не по индексу); при структурном удалении/перезагрузке правил фильтр сбрасывается, если ключ не найден.
- Bulk-выделение групп хранится как `std::vector<roller::Group>` по значению; удаление строк откладывается до конца обхода; удалённые группы исключаются из выбора.
- Поиск правил/групп: токены через пробел, каждый токен — подстрока названия Legacy в составе (регистронезависимо через `history::lower`).
- `historySales` пуста/не загружена: отключённая строка без падений; разные тексты для «истории нет», «нет валидных продаж», «фильтр ничего не дал».
- Кнопки фикса пишут журнал; после перезапуска плагина фикс сохранён.
- Уникальность ImGui ID: `PushID` на editor/list/table/строки (`sale.key` для продаж), иначе конфликты с `##through`.

---

### Task 1: `SalesRules.h` — вердикты, покрытие и операции фикса

**Files:**
- Create: `SalesRules.h`
- Modify: `MagebloodRoller.cpp` (`#include "SalesRules.h"` рядом с `#include "Roll.h"`)

**Interfaces:**
- Consumes: `roller::Rules`, `roller::Combo`, `roller::GroupRule`, `roller::Group`, `roller::groupOf`, `roller::Rules::containsAll`, `history::Sale`, `history::lower` (Roll.h, TradeHistory.h).
- Produces (namespace `sales`):
  - `enum class SaleState { Conflict, Protected, None };`
  - `struct SaleVerdict { SaleState state=SaleState::None; bool valid=false; int rule=-1; int groupRule=-1; int through=0; };` — `valid`: продажа прошла валидацию (hasLegacy, `groupOf` не nullopt, effect 25..50); `rule`: combo-причина конфликта (макс. through, при равенстве первый в исходном порядке), -1 если конфликта нет или причина — группа/always-excluded; `groupRule`: индекс группы-причины конфликта, -1 если нет; `through`: общий максимальный порог (0 если нет).
  - `constexpr SaleVerdict saleVerdict(const roller::Rules& rules, const history::Sale& sale);`
  - `constexpr void saleVerdicts(const roller::Rules& rules, const history::Sale* const* sales, size_t n, std::vector<SaleVerdict>& out, std::vector<int>& conflictPerRule);` — один прогон: вердикты по порядку + счётчики `conflictPerRule[i]` = число Conflict с `rule==i` (для Task 2); `conflictPerRule` передаётся готовым размером `rules.combinations.size()`.
  - `constexpr int comboGroupCount(const roller::Rules& rules, const roller::Combo& combo);` — сколько `rules.groups` содержат все уникальные ids combo (предпросмотр «покрывает N групп»).
  - `constexpr bool groupCovered(const roller::Rules& rules, const roller::GroupRule& group);` — есть combo с `containsAll(group.ids, combo)` И `combo.through >= group.through` (для «Скрывать покрытыми правилами»).
  - `constexpr int lowerCombosForSale(roller::Rules& rules, const history::Sale& sale);` — ранний возврат 0 для невалидной продажи и для always-excluded конфликта (`saleVerdict(...).rule==-1 && groupRule==-1`: combo-фикс там бессмысленен); иначе если `effect<=25` → 0 (порог 24 ниже минимума 25); всем combo с `containsAll(sale.legacy,combo) && through>=effect` поставить `through=min(49, effect-1)`; вернуть число изменённых.
  - `constexpr int dropCombosForSale(roller::Rules& rules, const history::Sale& sale);` — те же ранние возвраты 0; иначе удалить все combo с `containsAll(sale.legacy,combo)`; вернуть число удалённых.

- [ ] **Step 1: Скелет + падающие `static_assert` (сразу подключаем заголовок)**

Создать `SalesRules.h` (`#pragma once`, include `Roll.h`, `TradeHistory.h`, `<vector>`, `<algorithm>`, namespace `sales`) с объявлениями интерфейсов и пустыми `constexpr`-телами (возврат дефолтов). В конце файла — фикстура. В `MagebloodRoller.cpp` добавить `#include "SalesRules.h"` (без него `build.cmd` не увидит заголовок).

```cpp
namespace sales {
// ... объявления ...
constexpr bool selfTest() {
    // (a) combo-конфликт/защита: правило {1,5} до 30; effect=25 → Conflict, effect=31 → Protected.
    history::Sale s1{}; s1.hasLegacy=true; s1.effect=25; s1.legacy={1,5,12,4};
    history::Sale s2{}; s2.hasLegacy=true; s2.effect=31; s2.legacy={1,5,12,4};
    roller::Rules r1;
    if (!r1.addCombination({1,5},30)) return false;
    auto v=saleVerdict(r1,s1);
    if (!v.valid || v.state!=SaleState::Conflict || v.rule!=0 || v.through!=30) return false;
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
    if (v.state!=SaleState::Conflict || v.through!=40 || v.rule!=-1 || v.groupRule!=0) return false;
    // (g2) combo сильнее группы (50>40), но группа сама конфликтует (40>=35) → combo-фикс не спасает → причина группы.
    roller::Rules r5b; r5b.excludeGroup({1,4,5,12},40); r5b.addCombination({1,5},50);
    v=saleVerdict(r5b,s11);
    if (v.state!=SaleState::Conflict || v.rule!=-1 || v.groupRule!=0) return false;
    // (g3) группа ниже effect (30<35), combo конфликтует (50>=35) → причина combo: rule=0, groupRule=-1.
    roller::Rules r5c; r5c.excludeGroup({1,4,5,12},30); r5c.addCombination({1,5},50);
    v=saleVerdict(r5c,s11);
    if (v.state!=SaleState::Conflict || v.rule!=0 || v.groupRule!=-1) return false;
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
    // (i) старый журнал с повторами: combo {1,1} НЕ покрывает группу {1,1,5,5} через containsAll
    //     (used[] требует два слота 1 и один слот 5 — есть, но combo {1,1} требует два слота 1: OK)
    //     а вот группа {1,5,5,5} (ids {1,5}, 2 дублей) combo {1,1} НЕ покрывает: нужен слот 5.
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
    return true;
}
static_assert(selfTest());
}  // namespace sales
```

Заметки к фикстуре (исполнитель обязан проверить при реализации):
- `groupOf({1,4,5,12})` канонически = ids `{1,4,5,12}`, duplicates 0 — в (g) группа задана напрямую, OK.
- Все функции, вызываемые из `selfTest`, — `constexpr`.
- `comboGroupCount` считает группы по **составу** (уникальные ids combo ⊆ уникальные ids группы), без учёта порога — это предпросмотр «покрывает N групп». `groupCovered` — с условием `combo.through >= group.through`.

- [ ] **Step 2: Убедиться, что тест падает**

Run: `build.cmd` (из `X:\AI\Agents\Projects\MagebloodRoller`).
Expected: ошибка компиляции/`static_assert` (пустые тела возвращают дефолты → `selfTest()==false`).

- [ ] **Step 3: Реализовать `SalesRules.h`**

- `saleVerdict`: `valid` = `sale.hasLegacy && groupOf(sale.legacy).has_value() && effect в 25..50`; невалид → `SaleVerdict{}` (state=None, valid=false). Presence любого `rules.excluded` в `sale.legacy` → `Conflict{valid=true, rule=-1, groupRule=-1}` (проверяется первым, как в `decide()`). Иначе: `gThrough`/`gRule` = порог и индекс совпавшей точной группы (`groupOf(sale.legacy)==entry`, при нескольких — максимум); `cThrough`/`cRule` = max through и индекс первого при равенстве combo, где `rules.containsAll(sale.legacy,combo)` (использует кратность слотов — старые журнальные combo с повторами обрабатываются корректно); `through=max(gThrough,cThrough)`. Атрибуция: если `gThrough>=effect` → причина группы: `Conflict{rule=-1, groupRule=gRule}` (combo-фикс не гарантирует защиту, пока группа конфликтует); иначе если `cThrough>=effect` → `Conflict{rule=cRule}`; иначе если `through>0` → `Protected{rule=cThrough>0?cRule:-1, groupRule=(gThrough>=cThrough&&gThrough>0)?gRule:-1}`; иначе `None{valid=true}`.
- `saleVerdicts`: один проход по `sales`, заполняет `out` и `conflictPerRule[rule]++` для Conflict с `rule>=0`.
- `comboGroupCount`: для каждой группы — все уникальные ids combo входят в уникальные ids группы (направление: combo ⊆ группа); порог не учитывается.
- `groupCovered`: `containsAll(group.ids, combo) && combo.through >= group.through`.
- `lowerCombosForSale`: ранний возврат 0 при `!valid` или always-excluded конфликте (`saleVerdict(rules,sale).rule==-1 && groupRule==-1`); затем `effect<=25` → 0; иначе `newThrough=min(49,effect-1)` всем подходящим combo с `through>=effect`.
- `dropCombosForSale`: те же ранние возвраты 0; затем erase-remove по `containsAll`.

- [ ] **Step 4: Прогнать сборку**

Run: `build.cmd`. Expected: `MagebloodRoller.dll` собран, все `static_assert` (включая `Roll.h`) зелёные.

- [ ] **Step 5: Commit**

```bash
git add SalesRules.h MagebloodRoller.cpp docs/
git commit -m "add SalesRules.h: sale verdicts, coverage and fix operations"
```

---

### Task 2: «Исключения» — секции, поиск и скролл списка правил, счётчики

**Files:**
- Modify: `MagebloodRoller.cpp` (секция 1194-1291; состояние рядом с `comboThrough`, ~548)

**Interfaces:**
- Consumes: `sales::saleVerdicts`, `sales::comboGroupCount` (Task 1); `ruleOrder`, `describeCombo`, `threshold` (существующие).
- Produces: состояние `char comboSearch[64]={};`, `std::array<int,4> saleFilterKey{-1,-1,-1,-1}; int saleFilterSize=0; int saleTab=0;` (фильтр и вкладка продаж используются Task 5, объявляются здесь, чтобы Task 2 собирался самостоятельно); на кадр: `std::vector<const history::Sale*> salePtrs; std::vector<sales::SaleVerdict> verdicts; std::vector<int> conflictPerRule;`.

- [ ] **Step 1: Порядок секций и заголовки**

Переставить блоки в порядок: всегда-исключаемые Legacy → **Правила (сочетания)** → Группы → Продажи (Task 5). Вводную строку (1196) удалить. Перед чекбоксами Legacy: `ImGui::SeparatorText("Всегда исключать")`. Перед блоком сочетаний: `ImGui::SeparatorText("Правила")`. Перед группами оставить `ImGui::Text("Исключённые группы (%d из %d)")` + счётчики «Не покрыты правилами: N» и «Показано X из Y» (Task 4).

- [ ] **Step 2: Вердикты одним прогоном**

Перед рендером секции «Правила»: собрать `std::vector<const history::Sale*> salePtrs` из `historySales` (фильтрацию по effect/валидности делает `saleVerdict`), отсортировать по `time` убыв. в локальный вектор указателей (не мутировать `historySales` — его используют другие вкладки). `std::vector<int> conflictPerRule(rules.combinations.size(),0);` один вызов `sales::saleVerdicts(rules,salePtrs.data(),salePtrs.size(),verdicts,conflictPerRule)`. Использовать результат в Tasks 2 и 5 (один прогон на кадр). **Порядок кадра:** вердикты вычисляются до редактирования правил — структурные мутации (удаление правила, bulk, фиксы Task 5) применять так, чтобы в этом же кадре не принимать решений по устаревшим вердиктам: bulk-панель и таблица рендерятся после мутации с пересчётом `order` (Task 4), кнопки фикса Task 5 мутируют правила и сохраняют журнал по клику — статус в списке обновится в следующем кадре (это приемлемо и оговорено в Review Focus).

- [ ] **Step 3: Поиск и скроллируемый список правил**

`ImGui::PushID("comboList"); ImGui::SetNextItemWidth(235.0f); ImGui::InputText("Поиск правил##combo",comboSearch,sizeof(comboSearch));`. Порядок: `auto order=ruleOrder(rules.combinations,groupSort,0);`. Фильтр: разбить `comboSearch` на токены (`history::lower`), каждый токен должен входить в нижний регистр `describeCombo(...)`; все токены — AND. Список: `ImGui::BeginChild("comboList",ImVec2(0,190.0f),ImGuiChildFlags_Borders)`; `ImGuiListClipper clipper; clipper.Begin(int(order.size())); while (clipper.Step()) ...` — по строке 24 px.

- [ ] **Step 4: Счётчики в строках правил**

В строке после `describeCombo`: зелёный `ImGui::Text("покрывает N")`, `N=sales::comboGroupCount(rules,combo)`. Далее: если `conflictPerRule[i]>0` — `ImGui::TextLink`/`ImGui::SmallButton` «зароллит продажи: N» (красный через `PushStyleColor`); при клике: `saleFilterKey=combo.ids` (первые `combo.size` слотов, остаток -1), `saleFilterSize=combo.size`, `saleTab=0` (Task 5), прокрутка к панели. Если `conflictPerRule[i]==0` — `ImGui::TextDisabled("продаж не задевает")`.

- [ ] **Step 5: Сборка и ручной прогон**

Run: `build.cmd`; DLL в POE2Fixer, вкладка «Исключения».
Expected: порядок секций верный; «Всегда исключать» над чекбоксами; поиск «basalt» сворачивает список; длинный список скроллится; счётчики «покрывает N» и «зароллит продажи: N» видны.

- [ ] **Step 6: Commit**

```bash
git add MagebloodRoller.cpp
git commit -m "exceptions tab: section order, headers, searchable scrollable combo list with counters"
```

---

### Task 3: Конструктор правила — чипсы и предпросмотр

**Files:**
- Modify: `MagebloodRoller.cpp` (редактор сочетаний 1237-1271; состояние `comboPick`, ~547)

**Interfaces:**
- Consumes: `sales::comboGroupCount` (Task 1), `rules.addCombination` (Roll.h), `threshold`.
- Produces: состояние `bool comboPicked[16]={};` (индекс = **legacy id**, не позиция в `knownLegacy`); конструктор виден всегда (без `comboOpen`), начальный порог 30.

- [ ] **Step 1: Заменить 4 слот-комбо на чипсы**

Удалить цикл слотов (1242-1257) и состояние `comboPick` (включая присваивание `comboPick={0,0,0,0}` ~1238). `ImGui::TextUnformatted("Новое правило, содержит:")`; чипсы — в две строки по `ImGui::Checkbox` на каждый `knownLegacy[j]` с именем; индексация `comboPicked[knownLegacy[j].id]`. Когда выбрано 4 — `ImGui::BeginDisabled(true)` для невыбранных чипсов (снять можно всегда). Выбранный чипс подсвечивать (`PushStyleColor(ImGuiCol_Text/CheckMark,...)`).

- [ ] **Step 2: Предпросмотр и добавление**

Строка: `threshold(comboThrough)` (обернуть в `PushID("comboThrough")` — виджет использует `##through`) + зелёный «покрывает N групп», `N=sales::comboGroupCount(rules,pickedCombo)`, где `pickedCombo` собран из выбранных ids (`Combo{comboThrough, sortedIds, size}`). Кнопка «Исключить»: `ids.size()<2` → `comboHint="Выберите минимум два Legacy"`; >4 → та же подсказка; иначе `rules.addCombination(ids,comboThrough)`: false → «Такое сочетание уже добавлено»; успех → сброс `comboPicked`, `saveJournal()`.

- [ ] **Step 3: Сборка и ручной прогон**

Run: `build.cmd`; в Fixer: выбрать Amethyst+Basalt → предпросмотр показывает покрытие (число = независимый подсчёт по загруженному журналу; не зашивать конкретное значение); добавить → правило в списке с тем же «покрывает N» (предпросмотр и счётчик строки согласованы: оба `comboGroupCount`).

- [ ] **Step 4: Commit**

```bash
git add MagebloodRoller.cpp
git commit -m "combo editor: always-visible chip picker with live coverage preview"
```

---

### Task 4: Таблица групп — bulk-операции, фильтры, виртуальный скролл

**Files:**
- Modify: `MagebloodRoller.cpp` (блок групп 1212-1232; состояние ~545-548)

**Interfaces:**
- Consumes: `sales::groupCovered` (Task 1); `ruleOrder`, `threshold`, `describeValues` (существующие).
- Produces: состояние `std::vector<roller::Group> groupSel;` (по значению, `Group::operator==`), `char groupSearch[64]={};`, `bool hideCoveredGroups=true;`, `int bulkThrough=50;`.

- [ ] **Step 1: Фильтры и порядок**

`auto order=ruleOrder(rules.groups,groupSort,groupFilter);` затем: `groupSearch` — токены через пробел, каждый токен — подстрока `history::lower(describeValues(...))` (все токены AND); `hideCoveredGroups` — скрывать `sales::groupCovered(rules,group)`. Чекбокс «Скрывать покрытыми правилами» (default ON) рядом с «Показать группы»; подсказка «Скрытые группы продолжают действовать» остаётся при включённом скрытии. Счётчики: «Не покрыты правилами: N» (по всем группам), «Показано X из Y».

- [ ] **Step 2: Таблица со своим скроллом**

`ImGui::PushID("groupsTable"); ImGui::BeginTable("groupsTable",6,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_ScrollY,ImVec2(0,236.0f));` + `ImGui::TableSetupScrollFreeze(0,1)`. Колонки `[✓] 26 | № 36 | Состав stretch | Дубли 90 | Порог 110 | ⨯ 30` (крестик вместо «Убрать»). Строки через `ImGuiListClipper` по `order` после фильтров. Заголовок: чекбокс «выбрать все видимые» — применяет ко всему отфильтрованному `order` (не к диапазону clipper). Чекбокс строки: add/remove `Group` (значение) в `groupSel`. В строке `threshold(group.through)` в `PushID` исходного индекса (правка → `saveJournal()`); крестик «удалить» — **отложить**: собрать `std::vector<int> toRemove` и удалить после обхода (как текущий код 1216-1232), затем очистить `groupSel` от удалённых.

- [ ] **Step 3: Bulk-панель**

Над таблицей при `!groupSel.empty()`: «Выбрано: N», `threshold(bulkThrough)` в `PushID("bulkThrough")`, кнопки: «Установить порог» (через `GroupRule{g,bulkThrough}` заменить `through` совпадающим группам, очистить `groupSel`, `saveJournal()`), «Убрать выбранные» (удалить из `rules.groups`, очистить, `saveJournal()`), «Снять выделение». Bulk-панель рендерится до таблицы, поэтому мутация в этом же кадре безопасна: после удаления пересчитать `order` до рендера таблицы и исключить удалённые группы из `groupSel`.

- [ ] **Step 4: Сборка и ручной прогон**

Run: `build.cmd`; журнал из ~200 групп: прокрутка без тормозов; поиск «ruby», «ruby sulphur» (два токена); bulk-порог на 3 строках; удаление выбранных; выделение переживает удаление одной выбранной строки; «выбрать все видимые» + bulk на 50+ строках.

- [ ] **Step 5: Commit**

```bash
git add MagebloodRoller.cpp
git commit -m "groups: searchable virtual-scroll table with bulk threshold and removal"
```

---

### Task 5: Панель продаж

**Files:**
- Modify: `MagebloodRoller.cpp` (после блока групп; состояние ~545-548)

**Interfaces:**
- Consumes: `sales::SaleVerdict`, `sales::saleVerdicts` (Tasks 1-2, один прогон на кадр), `sales::lowerCombosForSale`, `sales::dropCombosForSale`; `saleFilterKey/saleFilterSize` (Task 2); `historySales`, `describeSorted`, `formatAmount`, `groupOf` (существующие).
- Produces: состояние `int shownConflicts=25, shownKeeps=25;` (`saleTab` объявлен в Task 2).

- [ ] **Step 1: Выборка, вердикты, фильтр**

`ImGui::SeparatorText("Продажи")`. Панельные строки = `verdicts` из единого прогона Task 2 Step 2 (все валидные продажи). Если задан `saleFilterKey`: найти в `rules.combinations` combo с тем же `(ids,size)`; не найден → сбросить `saleFilterKey={-1,-1,-1,-1}` и показать все; найден `ruleIdx` → оставить только вердикты `state==Conflict && rule==ruleIdx`. Над списком: чип «фильтр по правилу: <describeCombo>» + кнопка «Сбросить» (`saleFilterKey={-1,-1,-1,-1}; saleFilterSize=0;`).

- [ ] **Step 2: Вкладки и строки**

Два `ImGui::Selectable` в `PushID`-обёртке: «Зароллит: N» (красный) / «Оставит: M» (зелёный) — счётчики из вердиктов: «Зароллит» = Conflict; «Оставит» = Protected **и** валидные None (`valid && state==None` — продажа без применимых правил, роллер её оставит; невалидные продажи в панель не попадают). Сортировка: конфликты — по возрастанию `effect`; оставляемые — по убыванию `time`. Область `ImGui::BeginChild("saleList",ImVec2(0,240.0f),Borders)`; показывать первые `saleShown` (отдельный счётчик на вкладку) + кнопка «Показать ещё (осталось K)» (+25). Строка: время (10 симв.), **канонический** состав через `groupOf(sale.legacy)` — уникальные ids + «N дублей» отдельно (не печатать 4 слота с повторами), «эффект E% · C чар. · A CURRENCY · лига». Статусы: Conflict — красный «Зароллит: …»; при `rule>=0`: «правило — роллить до T%, этот пояс (E%) уже купили»; при `rule==-1 && groupRule>=0`: «точное правило группы — порог T%»; при `rule==-1 && groupRule==-1`: «пояс содержит всегда исключаемый Legacy». Protected — зелёный «Оставит: порог правила T%, этот пояс был E%». None — disabled «Оставит: правил для такого состава нет».

- [ ] **Step 3: Кнопки фикса (только устранимые конфликты)**

Для Conflict с `rule>=0` (combo-конфликт): если `sale.effect>25` — кнопка «Роллить только до {effect-1}%» → `n=lowerCombosForSale(...); if(n){saveJournal();}`; если `effect<=25` — danger-кнопка «Удалить правила состава» → `n=dropCombosForSale(...); if(n){saveJournal();}`. Для Conflict `rule==-1 && groupRule>=0` — кнопка «Изменить правило группы» (фокус/прокрутка к группе, без обещающего combo-фикса). Для `rule==-1 && groupRule==-1` (always-excluded) — кнопок нет. После любого фикса вердикты пересчитываются в следующем кадре автоматически (единый прогон Task 2); в этом же кадре список может показать устаревший статус — это приемлемо, решений по устаревшим вердиктам не принимать.

- [ ] **Step 4: Пустые состояния**

Различать: история не загружена → «Продаж ещё нет — загрузите историю во вкладке «История»»; история есть, валидных продаж нет → «Нет продаж с полным составом Legacy (25-50%)»; вкладка/фильтр пусты → «Нет конфликтов» / «Фильтр ничего не дал» + кнопка «Сбросить» при активном фильтре.

- [ ] **Step 5: Ручной прогон**

В Fixer с загруженной историей: счётчики вкладок; клик «зароллит продажи: N» → вкладка конфликтов, фильтр, только это правило; «Роллить только до E-1%» убирает продажу из «Зароллит» и снижает порог; при E=25% — «Удалить правила состава»; «Сбросить» возвращает полный список; удаление правила со сброшенным ключом фильтра — фильтр сам сбрасывается.

- [ ] **Step 6: Commit**

```bash
git add MagebloodRoller.cpp
git commit -m "exceptions tab: sales panel with rule filter and conflict fixes"
```

---

### Task 6: Сквозная проверка и регрессия

**Files:**
- Modify: none (только проверка; правки по находкам — в соответствующий Task)

- [ ] **Step 1: Чистая сборка**

Run: `build.cmd`; Expected: DLL собирается, все `static_assert` зелёные.

- [ ] **Step 2: Ручной чек-лист в POE2Fixer**

Заголовок «Всегда исключать»; чекбоксы Legacy сохраняются в journal; секции в порядке «Всегда исключать → Правила → Группы → Продажи»; конструктор чипсами с предпросмотром (2-4, не больше); поиск правил; скролл списка правил; таблица групп: скролл/поиск/токены/«Скрывать покрытыми правилами»/bulk/удаление; панель продаж: вкладки/фильтр по правилу/пагинация/фиксы/пустые состояния; после перезапуска плагина (перезагрузка journal.tsv) все изменения на месте; вкладки «Ролл», «Рюкзак», «История», «Настройки», «Система» не изменились.

- [ ] **Step 3: Проверка формата журнала**

`%APPDATA%\MagebloodReroller\journal.tsv`: строки только `excluded`/`group`/`combo` формата v1; пороги 25..50 или отсутствие колонки при 50.

- [ ] **Step 4: Commit хвостов (если были правки по находкам)**

```bash
git add MagebloodRoller.cpp SalesRules.h
git commit -m "exceptions UI: review fixes"
```