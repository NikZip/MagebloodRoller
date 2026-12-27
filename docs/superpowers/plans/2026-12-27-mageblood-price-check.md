# Mageblood Price Check Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** показывать ориентировочную рыночную цену конкретного Mageblood (по точному мультимножеству четырёх Legacy, включая дубликаты) в настройках Fixer и поверх поясов в рюкзаке, не меняя логику ролла и не превращая справочную цену в торговую команду.

**Architecture:** Чистые правила и построение запроса — в отдельных `PriceRules.h`/`TradeQuery.h`; сеть — в фоновом WinHTTP-клиенте `TradeClient` с очередью, кэшем и ограничением частоты; UI и оверлей в `MagebloodRoller.cpp` читают только готовый кэш. SDK-вызовы и отрисовка остаются на главном потоке. Цена носит справочный характер; журнал продаж остаётся ручным.

**Tech Stack:** C++20, MSVC 14.44, Windows SDK 10.0.28000, POE2Fixer SDK 6, Dear ImGui 1.93, WinHTTP, MIT single-header `nlohmann/json`.

## Global Constraints

- Платформа только Windows; сборка локальным `build.cmd` (без системной Visual Studio).
- Плагин для POE2Fixer 426+ (SDK 6); текущая база — опубликованная версия 0.4.0, репозиторий `https://github.com/NikZip/MagebloodRoller`.
- Никаких автокликов, инъекций и расхода валюты при цене: плагин только читает официальный trade2 API и делает read-only запросы.
- По умолчанию настройки ролла не меняются: источник «Оба» (сначала валютная вкладка), скорость «Быстро», лимит 0.
- Цена и журнал продаж **не влияют** на `Rules::decide`, очередь, `scanBatch` и `advance` в `Roll.h`/`MagebloodRoller.cpp`.
- Никаких секретов, токенов и личных данных в запросах/логах/репозитории. В trade2 уходит только публичный запрос по фильтрам предмета.
- Сетевые сбои, 429 и отсутствие лиги не блокируют игру и не останавливают ролл: просто «Цена: нет данных».
- Запрещено вручную вводить Legacy-индексы пользователю; простые понятные подсказки, минимум настроек.
- Публичный репозиторий: плагин собирается в `MagebloodRoller.dll`, релизный ZIP — `MagebloodRoller.zip` с единственным файлом `Plugins/MagebloodRoller/MagebloodRoller.dll`.
- Версии: после реализации поднять до `0.5.0` в `POEFIXER_PLUGIN_INFO` и `README.md`; опубликовать релиз автоматически (по постоянному разрешению пользователя), только после зелёных проверок.

## Search-first / Reuse

**Локальные факты (проверено):**
- `Projects/MagebloodRoller/sdk/POEFixer/plugin_sdk/PluginSDK.h`: есть `PricesService::LookupPriceByItem`, `GetRates`, `GetRevision`, `GetStatus`; `InventorySnapshot.Grid`/`ScreenX..`, `Game.IsAttached/IsInGame/IsMenuVisible/GetGameWindow`. HTTP-клиента и JSON-библиотеки в SDK нет; `ctx()->Game` не отдаёт текущую лигу.
- `MagebloodRoller.cpp` уже читает снимок рюкзака `funds[Bag].snap`, рисует статус в `DrawUI` через `ImGui::GetForegroundDrawList`, хранит правила и журнал в `config/journal.tsv`.
- `Roll.h` уже канонизирует `Legacy` через `combination` (сортировка); правило `duplicates = 4 - число различных Legacy` подтверждено по `Exiled-Exchange-2` (`renderer/src/parser/modifiers.ts`: `sumStatsByModType` группирует одинаковые `Legacy of #` по переводу; `create-unique-filters.ts`: `duplicates = 4 - legacies.length`).
- В EE2 `buildMageBloodNotFilter` (`pathofexile-trade.ts:1971+`) для `dupCount=1/2/3` использует приближение по числу уникальных Legacy и count-фильтры; распределение копий между типами там не различается. Наш точный запрос должен задавать `min = count` для каждого типа Legacy (сумма 4), а не только общий `duplicates`.

**Внешние варианты:**
- `Kvan7/Exiled-Exchange-2` (MIT, `HEAD` на 2026-12-27): берём только выборочные идеи — канонический ключ, `duplicates`, точный `min` по Legacy и чтение `trade2` кэша; не копируем приложение целиком.
- `POEFixer/NinjaPricer` (лицензия в репозитории не обнаружена): берём только архитектурные приёмы — якорь `ScreenX/Y/W/H` с fallback на `Grid`, `GetForegroundDrawList` вне меню / `GetBackgroundDrawList` под меню, чтение снимка не каждый кадр, отсутствие цены = ничего не рисуем. Код не копировать.
- JSON: собственная библиотека в проекте отсутствует; выбираем vendored `nlohmann/json` (MIT, один заголовок `third_party/nlohmann/json.hpp`) вместо самописного парсера; проверить актуальную версию и лицензию при добавлении.

**Решение:** adapt для `PriceRules`/`TradeQuery`, build для WinHTTP-клиента и кэша, reuse существующих `combination`, снимков и ImGui draw list.

**Что остаётся непроверенным до реализации (первый шаг с критерием):**
- Точные trade2 stat id для шести Legacy и `item.duplicates`; их нельзя угадывать. Критерий первого шага: получить их из официального `https://www.pathofexile.com/api/trade2/data/stats` (или эквивалентного ответа trade2), сопоставить все шесть названий и подтвердить тестовым запросом, что возвращаются Mageblood.
- Формат точного trade2-запроса для пары `min=count`; критерий: запрос для `{14,14,14,5}` не возвращает листинги `{14,14,5,5}`, а для `{10,3,14,13}` возвращает только нужный набор. Если API не поддерживает разные `min`, использовать count-группу с точными значениями и зафиксировать это тестом.
- Лига и доступ к trade2 из WinHTTP (TLS/Cloudflare/user-agent); если автоопределение лиги недоступно, пользователь один раз выбирает лигу в настройках, лига сохраняется в `roller.ini`.

## File Structure

- Create `Projects/MagebloodRoller/PriceRules.h` — pure C++: `PriceKey`, дедупликация/канонизация, `duplicates`, валидность, статические проверки.
- Create `Projects/MagebloodRoller/TradeQuery.h` — построение JSON-запроса по `PriceKey`, разбор ответа trade2, выбор минимальной цены и конвертация в Divine Orb; без Win32/SDK.
- Create `Projects/MagebloodRoller/TradeClient.h` и `TradeClient.cpp` — WinHTTP, фоновая очередь, TTL-кэш, backoff/429, отмена.
- Create `Projects/MagebloodRoller/third_party/nlohmann/json.hpp` — одинарный MIT-заголовок (вендорится, в ZIP не попадает).
- Modify `Projects/MagebloodRoller/build.cmd` — добавить `/FI third_party` при необходимости и `winhttp.lib` в линковку.
- Modify `Projects/MagebloodRoller/MagebloodRoller.cpp` — настройки лиги/отображения цены, колонка цены, запросы из idle-состояния, оверлей с ценниками, подстановка цены в журнал.
- Modify `Projects/MagebloodRoller/README.md` — раздел «Цены и league», ограничения, версия 0.5.0.
- Не менять `Roll.h` ради цены; `Rules::decide`, `source`, `RollReceipt` остаются без изменений.

---

### Task 1: Канонический ключ и число дубликатов (`PriceRules.h`)

**Files:**
- Create: `Projects/MagebloodRoller/PriceRules.h`
- Test: compile-time `static_assert` в том же файле + временная проверка `tmp/` (не коммитить).

**Interfaces:**
- Produces:
  - `namespace pricing { struct PriceKey { roller::Legacy combo; int duplicates; bool valid; }; }`
  - `constexpr PriceKey makePriceKey(const roller::Legacy&);`
  - `constexpr bool samePriceKey(const PriceKey&, const PriceKey&);`
  - `constexpr int duplicateCount(const roller::Legacy&);`

- [ ] **Step 1: Написать падающие проверки первыми.** В `PriceRules.h` добавить `static_assert` для:
  - `duplicateCount({14,14,14,5}) == 2` (три Topaz и один Gold → два дубликата);
  - `duplicateCount({10,3,14,13}) == 0`;
  - `makePriceKey({5,10,3,13}) == makePriceKey({13,3,5,10})` (порядок не важен);
  - `makePriceKey({-1,3,5,10}).valid == false`;
  - `PriceKey` для `{14,14,14,5}` равен ключу из переставленного `{5,14,14,14}`.
- [ ] **Step 2: Убедиться, что сборка падает из-за отсутствующего `makePriceKey`/`duplicateCount`:** `cmd.exe //c build.cmd` (предварительно подключить `#include "PriceRules.h"` в `MagebloodRoller.cpp` или отдельным `cl` в `tmp`). Ожидается ошибка компиляции, а не логическая FAIL.
- [ ] **Step 3: Реализовать минимально.** `makePriceKey` сортирует копию `Legacy` (`combination`), считает `std::unique`, `duplicates = 4 - uniqueCount`; невалидный id/минус даёт `valid=false`. Не использовать поля порядка строки как ключ.
- [ ] **Step 4: Повторить сборку.** Ожидается успешная компиляция всех `static_assert`; дополнительно прогнать временную симуляцию в `tmp/` с 50+ случайными перестановками и сверить `samePriceKey`.
- [ ] **Step 5: Commit.** `rtk git add PriceRules.h` + коммит `Add canonical Mageblood price key and duplicate count`.

---

### Task 2: Проверить и зафиксировать trade2 stat id и лигу

**Files:**
- Create: `Projects/MagebloodRoller/TradeIdentity.h` (таблица из шести `Legacy` id → trade stat id, `std::string_view`).
- Modify: `Projects/MagebloodRoller/MagebloodRoller.cpp` — только вызов проверки при старте (лог в статус UI, без остановки ролла).

**Interfaces:**
- Produces: `namespace pricing { struct LegacyTradeId { int legacyId; std::string_view tradeStat; }; inline constexpr LegacyTradeId legacyTradeIds[] = {...}; }`.

- [ ] **Step 1: Получить публичный справочник.** Read-only запрос к официальному trade2 `data/stats` (без логина/секретов, с осмысленным `User-Agent`). Найти записи `Legacy of Ruby`, `Legacy of Sapphire`, `Legacy of Topaz`, `Legacy of Bismuth`, `Legacy of Gold`, `Legacy of Sulphur` и их trade id; зафиксировать точный ответ/дату в комментарии рядом с таблицей.
- [ ] **Step 2: Подтвердить каждый id тестовым поисковым запросом (без покупок) для примера `{10,3,14,13}` и `{5,9,10,3}`.** Критерий приёмки: все шесть сопоставлены, минимум два запроса вернули `total > 0` и предметы Mageblood; если id не найден — остановиться и сообщить, не угадывать.
- [ ] **Step 3: Добавить `static_assert` полноты:** для каждого элемента `roller::knownLegacy` есть запись в `legacyTradeIds`, дублей id нет.
- [ ] **Step 4: Определить лигу.** Проверить официальный `trade2/data/leagues` для лиги пользователя; добавить поле `league` в `roller.ini` (по умолчанию пусто = «не выбрана»). Не подставлять Hardcore/Ruthless по догадке.
- [ ] **Step 5: Commit.** `rtk git add TradeIdentity.h` + коммит `Verify Mageblood trade stat identifiers and league configuration`.

---

### Task 3: Построитель запроса и разбор ответа (`TradeQuery.h`)

**Files:**
- Create: `Projects/MagebloodRoller/TradeQuery.h`
- Create: `Projects/MagebloodRoller/third_party/nlohmann/json.hpp` (MIT header, версия фиксируется в комментарии).
- Test: `tmp/` симуляция с фикстурами JSON; никаких сетевых вызовов в тесте.

**Interfaces:**
- Produces:
  - `struct TradeRequest { std::string url; std::string body; };`
  - `TradeRequest buildMagebloodSearch(const PriceKey&, const std::string& league);`
  - `struct MarketQuote { bool found=false; double amount=0; std::string currency; double divine=0; int listings=0; uint64_t fetchedAt=0; std::string error; };`
  - `MarketQuote parseMagebloodSearch(const std::string& searchJson, const std::string& fetchJson, float divineInChaos, float exaltedInChaos, uint64_t now);`

- [ ] **Step 1: Написать golden-тесты для тела запроса.** Проверить, что для `{14,14,14,5}` в `stats[0].filters` есть `Topaz` с `min:3` и `Gold` с `min:1`, а `{14,14,5,5}` даёт `min:2` для каждого; для `{10,3,14,13}` — четыре `min:1`. Включить `status: online`, сортировку по цене и уникальность Mageblood (структуру полей взять из рабочего запроса Task 2).
- [ ] **Step 2: Убедиться, что тест падает** до реализации: `cmd.exe //c build.cmd` не должен проходить.
- [ ] **Step 3: Реализовать `buildMagebloodSearch`.** Экранировать league, не хардкодить лигу; если `PriceKey.valid == false` вернуть пустой запрос/явную ошибку. Использовать `min = observed count` для каждого уникального Legacy; сумма всегда 4, поэтому набор должен быть точным. Если Task 2 показал, что trade2 иначе трактует `min`, заменить на count-группу с точными значениями и зафиксировать это в тесте.
- [ ] **Step 4: Реализовать `parseMagebloodSearch`.** Из search взять `id`/`result[]`; из fetch — все `price.amount/price.currency`, взять минимальную цену; сконвертировать `chaos`/`exalted` в divine по переданным курсам; для неизвестной валюты вернуть `currency` и `divine=0` без падения. Отсутствие результатов — `found=false`, не ошибка.
- [ ] **Step 5: Прогнать тесты.** Ожидается PASS на синтетике (divine 10, chaos 150 при курсе 15 → 10 divine; пустой ответ; битый JSON → `error` без исключения наружу).
- [ ] **Step 6: Commit.** `rtk git add TradeQuery.h third_party/nlohmann/json.hpp` + коммит `Build exact Mageblood trade queries and parse quotes`.

---

### Task 4: Фоновый WinHTTP-клиент (`TradeClient`)

**Files:**
- Create: `Projects/MagebloodRoller/TradeClient.h`
- Create: `Projects/MagebloodRoller/TradeClient.cpp`
- Modify: `Projects/MagebloodRoller/build.cmd` — добавить `winhttp.lib` в линковку и `TradeClient.cpp` в компиляцию.
- Test: `tmp/` юнит-тест через подменяемый транспорт; отдельный ручной read-only probe сети.

**Interfaces:**
- Produces:
  - `class TradeClient { public: void Configure(std::string league, float divineInChaos, float exaltedInChaos); void Request(const pricing::PriceKey&, bool force=false); void Tick(uint64_t now); void Stop(); std::optional<pricing::MarketQuote> Lookup(const pricing::PriceKey&) const; ... };`
- Не вызывает `ctx()`/SDK из рабочего потока; только `std::mutex`, очередь и `std::jthread`.

- [ ] **Step 1: Написать тест очереди и кэша с fake transport.** Сценарий: два одинаковых `Request` → один сетевой вызов; TTL истёк → повторный вызов; 429/ошибка → запись `error`, повтор не раньше backoff; `Stop` завершает поток без зависания.
- [ ] **Step 2: Убедиться, что тест падает** без `TradeClient`.
- [ ] **Step 3: Реализовать WinHTTP.** `WinHttpOpen`, `WinHttpConnect` к trade2 host, `WinHttpOpenRequest(..., WINHTTP_FLAG_SECURE)`, разумные таймауты (connect/response ≤ 8 с), `User-Agent`; статус 429 → `Retry-After`/backoff; ответ > лимита отбрасывать. Вся сеть в worker; результаты складывать в map по `PriceKey`; главный поток забирает через `Lookup`/`Tick`.
- [ ] **Step 4: Ограничить частоту.** Один активный запрос, минимум 1 с между поисками, кэш 10 минут, ручное «Обновить» не чаще 30 с на ключ. При отключении плагина/выходе — `Stop` и join.
- [ ] **Step 5: Проверить сборку и DLL.** `cmd.exe //c build.cmd`, затем проверка загрузки `MagebloodRoller.dll` через ctypes; сетевой probe выполнить отдельно только для известной комбинации Task 2; ожидается `HTTP 200`, `total > 0` или зафиксированная причина блокировки.
- [ ] **Step 6: Commit.** `rtk git add TradeClient.h TradeClient.cpp build.cmd` + коммит `Add throttled background Mageblood price client`.

---

### Task 5: Настройки Fixer, колонка цены и журнал

**Files:**
- Modify: `Projects/MagebloodRoller/MagebloodRoller.cpp`
- Modify: `Projects/MagebloodRoller/README.md`
- Test: `tmp/` симуляция чистых функций + сборка; проверить, что `Roll.h` не содержит вызовов цены.

**Interfaces:**
- В `Roller`: `TradeClient prices;`, настройки `bool showPrices=true; std::string league;`, кэш `PriceQuote` по `PriceKey`. Цена никогда не передаётся в `rules.decide`/`scanBatch`/`advance`.
- `priceText(const PriceKey&, const MarketQuote&)` — локальная функция UI: «~N Divine» или «Цена: …».

- [ ] **Step 1: Подключить `TradeClient` в `OnEnable/OnDisable`.** В `OnEnable` загрузить лигу/флаг из `roller.ini`; в `OnDisable` остановить worker до освобождения ресурсов. В `SaveSettings` сохранять новые поля; при отсутствии `DirectoryPath` не падать.
- [ ] **Step 2: Обновлять котировки только из idle.** В `DrawUI` при `phase==Idle`, in-game и открытом рюкзаке собирать ключи `belts`, отправлять не более одного запроса на ключ за тик, `prices.Tick(now)`; при `GetRevision()` от `ctx()->Prices` сбрасывать TTL (курсы могли измениться). Не выполнять сетевые запросы в `advance`.
- [ ] **Step 3: UI таблицы.** Добавить колонку «Цена» в таблицу рюкзака: состояния `…`, `нет данных`, `~N Divine`, `ошибка`; отдельная кнопка «Обновить цены» и поле/комбо лиги (если SDK не отдаёт лигу, выбор сохраняется). Показать подсказку «Цена ориентировочная, по минимальному листингу trade2; не гарантия продажи». В панели продаж показывать текущую цену и кнопку «Подставить цену» (только заполняет поле, пользователь сам жмёт «Записать продажу»).
- [ ] **Step 4: Проверка независимости.** `rtk grep -n "pricing\\|TradeClient\\|price" Roll.h` — пусто; временная симуляция `advance` для `Both` и `Stash` проходит так же, как в 0.4.0 (2 ПКМ/2 ЛКМ и 1 ПКМ/2 ЛКМ соответственно).
- [ ] **Step 5: Сборка.** `cmd.exe //c build.cmd` без ошибок; запуск ctypes-проверки загрузки DLL.
- [ ] **Step 6: Commit.** `rtk git add MagebloodRoller.cpp README.md` + коммит `Show reference Mageblood prices in Fixer settings and sales panel`.

---

### Task 6: Ценники поверх поясов в рюкзаке

**Files:**
- Modify: `Projects/MagebloodRoller/MagebloodRoller.cpp`
- Test: `tmp/` проверка чистой геометрии; ручная проверка пользователем в игре.

**Interfaces:**
- `WantsOverlay()` возвращает true при активном ролле, уведомлении или включённой цене в игре.
- Новая чистая функция `bool priceTagRect(const InventorySnapshot&, const InventoryItem&, float& x, float& y, float& w, float& h)` для якоря.

- [ ] **Step 1: Написать тесты геометрии.** `ScreenValid` приоритетен (`ScreenX/Y/W/H`), иначе `Grid.GridScreenX + SlotX * CellSize` и аналогично Y; невалидная сетка/нулевой `CellSize` → `false`; прямоугольник не выходит за экран; нулевая цена не рисуется.
- [ ] **Step 2: Реализовать отрисовку по образцу NinjaPricer.** В `DrawUI` после обновления снимка, если включена цена, игра запущена и рюкзак открыт: выбрать `ImGui::GetBackgroundDrawList()` при открытом меню Fixer и `GetForegroundDrawList()` иначе; для каждого Mageblood в `funds[Bag].snap.Value.Items` найти котировку по `PriceKey` и нарисовать компактную плашку `≈N Divine` в правом верхнем углу ячейки с адаптивным размером шрифта (не поверх предмета/никаких кликов). Если цены нет — не рисовать ничего.
- [ ] **Step 3: Не блокировать игру.** Оверлей использует только кэш и не делает SDK-опрос чаще, чем существующий `refresh`; при `!IsInGame()`/`!IsAttached()` выйти сразу; при открытом меню рисовать под панелями, не перекрывая настройки.
- [ ] **Step 4: Настройка отображения.** Чекбокс «Показывать цену на поясах в рюкзаке» (по умолчанию включён), сохраняется в `roller.ini`; в README описать ограничения масштаба/UI и отсутствие цены без лиги.
- [ ] **Step 5: Сборка и проверка.** `cmd.exe //c build.cmd`; симуляция геометрии PASS; ручная проверка — открыть рюкзак с Mageblood, закрыть Fixer: плашка видна; при отсутствии сети/лиги плашек нет и ошибок в игре не возникает.
- [ ] **Step 6: Commit.** `rtk git add MagebloodRoller.cpp README.md` + коммит `Draw reference Mageblood price tags over backpack items`.

---

### Task 7: Финальная интеграция, документация и релиз 0.5.0

**Files:**
- Modify: `Projects/MagebloodRoller/README.md`
- Modify: `Projects/MagebloodRoller/MagebloodRoller.cpp` (версия только после зелёных тестов)
- No changes: `Roll.h` правила ролла.

- [ ] **Step 1: Проверить журнал и цену.** В панели продаж цена отображается, «Подставить цену» заполняет поле, запись продажи по-прежнему не меняет очередь; журнал `config/journal.tsv` читается/пишется после обновления версии. Временный тест roundtrip: продажа, отметка, правила исключений сохраняются и загружаются.
- [ ] **Step 2: Полный набор проверок.** `cmd.exe //c build.cmd`; ctypes-проверка экспорта `CreatePlugin/DestroyPlugin/PluginSDK_GetInfo/PluginSDK_AttachHost`; временные симуляции `Both`/`Stash`; статические проверки `PriceRules`/`TradeIdentity`; `rtk git diff --check`.
- [ ] **Step 3: README.** Добавить раздел: лига, источники цены (trade2 + курсы хоста), точный Legacy-фильтр и дубликаты, ограничения (цена — ориентир; точный процент эффекта/имплиситы могут влиять; нет автозаписи продаж), приватность (только публичный запрос), лицензия/атрибуция EE2-идеи.
- [ ] **Step 4: Версия и релиз.** Поднять `0.5.0` в `POEFIXER_PLUGIN_INFO` и README; добавить изменения в git, запушить; собрать `tmp/MagebloodRoller.zip` с `Plugins/MagebloodRoller/MagebloodRoller.dll`; создать GitHub release `v0.5.0` (Label `latest`), проверить анонимную загрузку и побайтовое совпадение DLL.
- [ ] **Step 5: Очистка.** Удалить `tmp/*.obj/.exp/.lib/.zip`, временные скрипты и `tmp/config`; `rmdir tmp`, если пусто; проверить `rtk git status --short --branch`.
- [ ] **Step 6: Передать пользователю.** Кратко: ссылка на релиз, что проверено автоматически, что нужно проверить в игре (открыть рюкзак с Mageblood, увидеть плашки, проверить лигу, отсутствие запросов/ошибок при отключённой сети). Не тратить валюту и не инжектировать плагин автоматически.

---

## Verification Matrix

| Проверка | Команда/метод | Критерий |
|---|---|---|
| Компиляция и встроенные `static_assert` | `cmd.exe //c build.cmd` | exit 0, все проверки `PriceRules`/`TradeIdentity`/`Roll.h` прошли |
| Загрузка DLL и экспорт | Python ctypes: `CreatePlugin`, `DestroyPlugin`, `PluginSDK_GetInfo`, `PluginSDK_AttachHost` | без исключений, указатели валидны |
| Симуляция ролла | временный `tmp/check.py` на fake mouse/snapshot | `Both`: 2 ПКМ, 2 ЛКМ, 2 пары Shift; `Stash only`: 1 ПКМ, 2 ЛКМ, 1 пара Shift |
| Журнал/правила | временный roundtrip `loadJournal/saveJournal` | правила, отметки, цены продаж совпадают после загрузки |
| Запрос цены | read-only probe Task 2–3 | точный запрос не содержит чужое распределение дублей; пустой ответ не ошибка |
| Оверлей | ручная проверка в игре | плашка только при найденной цене; нет кликов/расхода; не перекрывает меню |
| Релизный ZIP | анонимная загрузка GitHub latest | один файл `Plugins/MagebloodRoller/MagebloodRoller.dll`, побайтовое совпадение |

## Unknowns/Risks and Stop Rules

- **Trade stat id**: не угадывать; если `data/stats` или тестовый запрос не подтверждает id — остановить Task 2 и не выпускать фичу с фиктивными ценами.
- **Точный `min=count`**: если trade2 не различает распределение, использовать count-группу только с точными значениями; не подменять «примерной ценой» без подписи.
- **TLS/сеть**: WinHTTP может не пройти корпоративный proxy/Cloudflare; ошибка сети показывается в UI как «нет данных», ролл не останавливается.
- **Лига**: SDK не отдаёт текущую лигу; пользователь выбирает вручную/из ответа leagues, выбор сохраняется. Не отправлять запросы без выбранной лиги.
- **Автозапись продаж**: SDK не даёт подтверждённого события продажи/цены; не считать исчезновение пояса продажей. Журнал остаётся ручным (цена — справочная).
- **Лицензии**: идеи EE2 — MIT с атрибуцией; NinjaPricer не копировать (лицензия не подтверждена); `nlohmann/json` — MIT с сохранением заголовка лицензии.
