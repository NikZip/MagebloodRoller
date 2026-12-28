# Omen Guard + удаление «Журнала продаж» — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Не допускать ruin-роллов из-за armed Omen of the Blessed (детект по красной рамке, вынос в сток один раз при старте цикла) и удалить старый ручной «Журнал продаж».

**Architecture:** Всё в существующем `MagebloodRoller.cpp` (проект-конвенция: один cpp + маленькие заголовки). Детект armed — пиксельная выборка рамки item-прямоугольника через BitBlt с desktop DC; вынос — drag (LMB down/move/up) в пустую ячейку открытого стока; верификация ре-сканом рюкзака. Журнал удаляется вместе с UI и `sale`/`mark` строками `journal.tsv`; правила ролла остаются.

**Tech Stack:** C++20, Win32 (SendInput/BitBlt), ImGui, vendored PoE2Fixer SDK v6.

## Global Constraints

- Сборка только через `build.cmd` в корне проекта (`cmd.exe //c build.cmd` из Git Bash, cwd=корень).
- Новые зависимости не добавлять; переиспользовать существующие `sendMouse`, `center`, сканы `ctx()->Inventory.ReadSnapshot`, `EnumerateStashTabs`.
- Проверка Omen выполняется **один раз** при старте цикла (`requestStart`), не на каждой диспетчеризации.
- Fail-safe-вынос убран по решению пользователя: capture unknown → Omen НЕ трогаем, предупреждаем, ролл продолжается.
- Секреты не в репо; версия поднимается в `POEFIXER_PLUGIN_INFO` и User-Agent `SalesSync.h` только в задаче 4.

### Search-first / Reuse

- Локальные доказательства: `sendMouse` (MagebloodRoller.cpp:308) уже делает absolute-координаты через `absoluteAxis`; `center()` (:266) считает центр item по grid; `InventoryGrid`/`Inventory` (sdk PluginSDK.h:1291-1320) дают `TotalBoxesX/Y`, `GridScreenX/Y`, `CellSize`; armed-флага в SDK нет (проверено: `InventoryItemAbi`, сервисы чтения) — поэтому red-frame sampling.
- Внешние опции не нужны: BitBlt desktop DC — стандартный способ снять composited-кадр DirectX-окна.
- Решение: helpers-свободные функции рядом с `sendMouse`; drag расширяет существующую механику кликов.
- Непроверено: порог красного кадра и DPI-масштаб — калибруются в бою по логам (задача 4).

---

### Task 1: Helpers — red-frame sampling, drag, пустая ячейка стока

**Files:**
- Modify: `MagebloodRoller.cpp` (вставить после `sendMouse`, ~строка 326)

**Interfaces:**
- Produces: `enum class OmenState { Armed, NotArmed, Unknown };`
  `OmenState omenArmed(HWND window,const PluginSDK::InventoryItem& item);`
  `bool dragMouse(HWND window,POINT from,POINT to);`
  `bool emptyStashCell(const PluginSDK::InventorySnapshot& snap,POINT& out);`
- Consumes: существующие `absoluteAxis`, тип `PluginSDK::InventorySnapshot`.

- [ ] **Step 1: Добавить helpers** (BitBlt только через HBITMAP в compatible DC)

```cpp
enum class OmenState { Armed, NotArmed, Unknown };

OmenState omenArmed(HWND window,const PluginSDK::InventoryItem& item) {
    if (!item.ScreenValid || !window) return OmenState::Unknown;
    int w=int(item.ScreenW), h=int(item.ScreenH);
    if (w<8 || h<8 || w>512 || h>512) return OmenState::Unknown;
    POINT origin{};
    if (!ClientToScreen(window,&origin)) return OmenState::Unknown;
    HDC screen=GetDC(nullptr);
    if (!screen) return OmenState::Unknown;
    HDC mem=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,w,h);
    HGDIOBJ old=SelectObject(mem,bmp);
    int red=0,black=0,total=0;
    if (BitBlt(mem,0,0,w,h,screen,origin.x+int(item.ScreenX),origin.y+int(item.ScreenY),SRCCOPY)) {
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=w;
        info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        std::vector<BYTE> bits(size_t(w)*h*4,0);
        if (GetDIBits(mem,bmp,0,h,bits.data(),&info,DIB_RGB_COLORS)) {
            for (int y=1;y<h-1;++y) for (int x=1;x<w-1;++x) {
                // рамка идёт по краю иконки: смотрим полосу 2..4 пикселя от границы
                if (x>4 && x<w-5 && y>4 && y<h-5) continue;
                auto px=&bits[(size_t(y)*w+x)*4];
                int b=px[0],g=px[1],r=px[2];
                ++total;
                if (r==0 && g==0 && b==0) ++black;
                else if (r>=150 && g<=80 && b<=80) ++red;
            }
        }
    }
    SelectObject(mem,old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr,screen);
    if (total==0 || black>total/2) return OmenState::Unknown;  // чёрный кадр = captura не сработала
    return red>=16?OmenState::Armed:OmenState::NotArmed;
}

bool dragMouse(HWND window,POINT from,POINT to) {
    if (!window || GetForegroundWindow()!=window) return false;
    auto abs=[&](POINT p){ return POINT{absoluteAxis(p.x,GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_CXVIRTUALSCREEN)),
                                          absoluteAxis(p.y,GetSystemMetrics(SM_YVIRTUALSCREEN),GetSystemMetrics(SM_CYVIRTUALSCREEN))}; };
    auto move=[&](POINT p){ auto e=mouseEvent(p.x,p.y,0); return SendInput(1,&e,sizeof(INPUT))==1; };
    auto btn=[&](DWORD flags){ auto e=mouseEvent(abs(from).x,abs(from).y,flags); return SendInput(1,&e,sizeof(INPUT))==1; };
    auto a=abs(from), b=abs(to);
    if (!move(a)) return false;
    if (!btn(MOUSEEVENTF_LEFTDOWN)) return false;
    for (int i=1;i<=6;++i) {
        POINT mid{a.x+(b.x-a.x)*i/6,a.y+(b.y-a.y)*i/6};
        auto e=mouseEvent(mid.x,mid.y,0);
        if (SendInput(1,&e,sizeof(INPUT))!=1) return false;
        Sleep(16);
    }
    auto up=mouseEvent(b.x,b.y,MOUSEEVENTF_LEFTUP);
    return SendInput(1,&up,sizeof(INPUT))==1;
}

bool emptyStashCell(const PluginSDK::InventorySnapshot& snap,POINT& out) {
    if (!snap.Ready || !snap.Value.Grid.Valid || snap.Value.Grid.CellSize<1) return false;
    const auto& grid=snap.Value.Grid;
    for (int sy=0;sy<snap.Value.TotalBoxesY;++sy) {
        for (int sx=0;sx<snap.Value.TotalBoxesX;++sx) {
            bool occupied=false;
            for (const auto& it:snap.Value.Items)
                if (sx>=it.SlotX && sx<it.SlotX+it.Width && sy>=it.SlotY && sy<it.SlotY+it.Height) { occupied=true; break; }
            if (!occupied) {
                out=POINT{int(grid.GridScreenX+(sx+0.5f)*grid.CellSize),
                          int(grid.GridScreenY+(sy+0.5f)*grid.CellSize)};
                return true;
            }
        }
    }
    return false;
}
```

- [ ] **Step 2: Сборка**

Run: `cmd.exe //c build.cmd` (cwd=корень проекта).
Expected: без ошибок (helpers пока не используются — только компиляция).

- [ ] **Step 3: Commit**

```bash
rtk git add MagebloodRoller.cpp
rtk git commit -m "Add Omen red-frame detector, drag helper and empty-stash-slot search"
```

---

### Task 2: Интеграция guard в requestStart

**Files:**
- Modify: `MagebloodRoller.cpp` — член-класс `omenGuard()` рядом с `requestStart()` (:743); вызов внутри `requestStart` перед `phase=Countdown`; член `std::string omenWarn;` рядом с `sessionStatus`; показ `omenWarn` в UI.

**Interfaces:**
- Consumes: helpers из Task 1, `ctx()->Inventory.ReadSnapshot(1)` (рюкзак), `ctx()->Game.EnumerateStashTabs(PluginSDK::StashDomain::Own)` + `inv.ReadSnapshot(tab)` (сток), `dbgLog`.
- Produces: `requestStart` не стартует цикл, если armed-Omen не удалось убрать; член `omenWarn` для UI.

- [ ] **Step 1: Метод omenGuard**

```cpp
    bool omenGuard(HWND window) {
        auto bag=ctx()->Inventory.ReadSnapshot(1);
        std::vector<const PluginSDK::InventoryItem*> omens;
        for (const auto& it:bag.Value.Items)
            if (it.BaseTypeName=="Omen of the Blessed" || it.UniqueName=="Omen of the Blessed")
                omens.push_back(&it);
        if (omens.empty()) return true;
        for (const auto* omen:omens) {
            auto state=omenArmed(window,*omen);
            if (state==OmenState::Unknown) {
                omenWarn="Omen of the Blessed: состояние не прочитано — не тронут";
                dbgLog("omen: captura unknown, не трогаю");
                continue;
            }
            if (state==OmenState::NotArmed) continue;
            dbgLog("omen: armed, уношу в сток");
            auto tabs=ctx()->Game.EnumerateStashTabs(PluginSDK::StashDomain::Own);
            int tab=-1;
            for (const auto& t:tabs.Tabs) if (t.IsActive==1) tab=t.Index;
            if (tab<0) { dbgLog("omen: сток не открыт"); return false; }
            auto stash=ctx()->Inventory.ReadSnapshot(tab);
            POINT dst;
            if (!emptyStashCell(stash,dst)) { dbgLog("omen: нет пустой ячейки"); omenWarn="Сток полон — освободите место"; return false; }
            POINT src{int(omen->ScreenX+omen->ScreenW/2),int(omen->ScreenY+omen->ScreenH/2)};
            if (!dragMouse(window,src,dst)) { dbgLog("omen: drag не удался"); return false; }
            Sleep(300);
            auto bag2=ctx()->Inventory.ReadSnapshot(1);
            for (const auto& it:bag2.Value.Items)
                if (it.Address==omen->Address) { dbgLog("omen: остался в рюкзаке"); omenWarn="Omen не ушёл из рюкзака"; return false; }
        }
        return true;
    }
```

- [ ] **Step 2: Вызов в requestStart + член omenWarn + UI**

В `requestStart` после проверок `IsInGame`/`limit` добавить:

```cpp
        omenWarn.clear();
        if (!omenGuard(ctx()->Game.GetGameWindow())) return stop("Omen of the Blessed в рюкзаке — освободите сток или уберите вручную");
```

Член рядом с `sessionStatus` (:404): `std::string omenWarn;`.
Показ в секции «Рюкзак» перед таблицей (:1250):

```cpp
            if (!omenWarn.empty()) ImGui::TextColored(red,"%s",omenWarn.c_str());
```

- [ ] **Step 3: Сборка**

Run: `cmd.exe //c build.cmd`. Expected: чисто.

- [ ] **Step 4: Commit**

```bash
rtk git add MagebloodRoller.cpp
rtk git commit -m "Omen Guard: block cycle start when armed Omen cannot be moved to stash"
```

---

### Task 3: Удаление «Журнала продаж»

**Files:**
- Modify: `MagebloodRoller.cpp` — удалить блоки ниже.

**Interfaces:**
- Consumes: ничего нового; удаляет `sales`, `marked`, `sale*`, `salesLabel`, `isMarked`, `setMarked`, `profitText`, `todayText`, `priceText`, struct `Sale` (проверить, что `history::Sale` не зависит — не зависит, отдельный namespace).
- Produces: `journal.tsv` хранит только `excluded`/`group`/`combo`; старые `mark`/`sale`-строки терпимо пропускаются.

- [ ] **Step 1: Удалить UI и логику**

Удалить целиком:
1. struct `Sale` и `profitText`/`todayText`/`priceText` (~200-216) — но проверить, что `priceText` не используется в истории (используется только в sale-диалоге).
2. Члены `std::vector<Legacy> marked; std::vector<Sale> sales;` (:402-403) и `saleOpen/saleError/saleCombo/salePrice/saleUnit/saleNotice` (:502-506).
3. В `saveJournal`: циклы записи `mark` (:580-582) и `sale` (:583-587).
4. В `loadJournal`: ветки `mark`/`sale` (:641-652), векторы `loadedMarks/loadedSales`, присваивания `marked=`/`sales=` (:656-657).
5. `isMarked`/`setMarked`/`salesLabel` (:660-680).
6. В таблице поясов: колонка «Продажи» — header `TableSetupColumn("Продажи"...)` (:1255) и ячейка (:1279-1286); счётчики колонок `showPrices?6:5` → `showPrices?5:4` (:1251); индексы колонок 4→3 и 5→4 (:1287-1299).
7. Sale-диалог (:1320-1351) и CollapsingHeader «Журнал продаж» (:1353 до его `ImGui::EndCollapsingHeader`).

- [ ] **Step 2: Сборка**

Run: `cmd.exe //c build.cmd`. Expected: чисто (все удаления самодостаточны).

- [ ] **Step 3: Commit**

```bash
rtk git add MagebloodRoller.cpp
rtk git commit -m "Remove legacy manual sales journal; journal.tsv keeps roll rules only"
```

---

### Task 4: Версия, сборка, боевая приёмка

**Files:**
- Modify: `MagebloodRoller.cpp` (`POEFIXER_PLUGIN_INFO` 0.6.7), `SalesSync.h` (User-Agent 0.6.7).

- [ ] **Step 1: Поднять версию до 0.6.7 в обоих местах, собрать**

Run: `cmd.exe //c build.cmd`. Expected: чисто.

- [ ] **Step 2: Commit + тег не ставить до приёмки пользователя**

```bash
rtk git add MagebloodRoller.cpp SalesSync.h
rtk git commit -m "Bump version to 0.6.7"
```

- [ ] **Step 3: Боевая приёмка пользователем (чек-лист из спеки)**

- Armed-Omen в рюкзаке → плагин уносит его в сток и стартует ролл.
- Unarmed-Omen → не трогает.
- Capture unknown → `omenWarn` в UI + строка в debug.log, ролл продолжается.
- Сток полон → цикл не стартует, сообщение понятно.
- Старый journal.tsv с mark/sale загружается без ошибки; «Журнал продаж» исчез из UI.
- Калибровка: в debug.log смотреть `omen:` строки; при промахе порога (`red>=16`) подогнать константы и геометрию полосы.

- [ ] **Step 4: После приёмки — тег v0.6.7 + GitHub release (zip со слешами, как в 0.6.5/0.6.6).**