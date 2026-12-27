#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"
#include "Roll.h"
#include "plugin_sdk/PluginUi.h"
#include <cmath>
#include <tuple>
#include <string_view>

namespace {
using namespace roller;
using Item = PluginSDK::InventoryItem;
using Snapshot = PluginSDK::InventorySnapshot;
struct Target {
    uintptr_t address;
    int x,y;
    bool operator==(const Target&) const = default;
};
struct Belt {
    Target target;
    Legacy values{-1,-1,-1,-1};
    bool eligible=false;
    bool readable=true;
    std::string raw;
};
struct Wallet {
    int total=0;
    Item stack{};
    Snapshot snap{};
};

Belt inspect(const Item& i, const PluginSDK::ItemMods& mods) {
    Belt b{{i.Address,i.SlotX,i.SlotY}};
    b.readable=mods.Valid;
    if (!b.readable || mods.Rarity!=3 || !mods.IsIdentified || mods.IsCorrupted || mods.IsMirrored) return b;
    b.eligible=true;
    for (auto& m:mods.ExplicitMods) {
        b.raw+=m.Id+" / "+m.StatKey+" : "+std::to_string(m.Value0)+", "+std::to_string(m.Value1)+"\n";
        for (int n=0;n<4;n++) if (m.StatKey=="local_unique_mages_legacy_"+std::to_string(n+1)) {
            if (b.values[n]!=-1 || !(m.Value0>=0 && m.Value0<=65535) || std::floor(m.Value0)!=m.Value0) {
                b.values.fill(-1); return b;
            }
            b.values[n]=int(m.Value0);
        }
    }
    return b;
}

bool possibleStorage(const PluginSDK::Inventory& inv,const char* label) {
    int id=inv.InventoryId;
    if (id==1 || PluginSDK::IsGuildStashInventory(inv) || PluginSDK::IsMerchantTabInventoryId(id) ||
        id==PSDK_INVENTORY_ID_NPC_SHOP || id==PSDK_INVENTORY_ID_RITUAL_SHOP) return false;
    std::string_view name=label?label:"";
    for (auto prefix:{"MainInventory","BodyArmour","Weapon","Offhand","Helm","Amulet","Ring","Gloves",
                     "Boots","Belt","Flask","Cursor","Trinket","Charm","Guild","Ritual","Merchant","Trade","Vendor","Shop"})
        if (name.starts_with(prefix)) return false;
    return true;
}

bool hasPosition(const PluginSDK::Inventory& inv,const Item& i) {
    if (i.ScreenValid) return i.ScreenW>0 && i.ScreenH>0 && i.ScreenX>=0 && i.ScreenY>=0;
    return inv.Grid.Valid && inv.Grid.CellSize>0 && i.SlotX>=0 && i.SlotX<inv.TotalBoxesX &&
           i.SlotY>=0 && i.SlotY<inv.TotalBoxesY;
}

bool divine(const Item& i) {
    return i.Address && i.StackCount>0 && (i.Path=="Metadata/Items/Currency/CurrencyModValues" ||
           i.BaseTypeName=="Divine Orb" || i.BaseTypeName=="Божественная сфера");
}

Wallet wallet(Snapshot snap) {
    Wallet w;
    w.snap=std::move(snap);
    for (auto& i:w.snap.Value.Items) {
        if (!divine(i)) continue;
        if (hasPosition(w.snap.Value,i) && (!w.stack.Address || i.ScreenValid && !w.stack.ScreenValid)) w.stack=i;
        w.total+=i.StackCount;
    }
    return w;
}

bool center(HWND window,const Snapshot& snap,const Item& i,POINT& pt) {
    auto& grid=snap.Value.Grid;
    float x=i.ScreenX+i.ScreenW/2, y=i.ScreenY+i.ScreenH/2;
    if (!i.ScreenValid) {
        if (!grid.Valid || grid.CellSize<=0) return false;
        x=grid.GridScreenX+(i.SlotX+0.5f)*grid.CellSize;
        y=grid.GridScreenY+(i.SlotY+0.5f)*grid.CellSize;
    } else if (i.ScreenW<=0 || i.ScreenH<=0) return false;
    RECT rect{};
    if (!GetClientRect(window,&rect) || !(x>0 && y>0 && x<rect.right && y<rect.bottom)) return false;
    pt={LONG(x),LONG(y)};
    return ClientToScreen(window,&pt) && WindowFromPoint(pt)==window;
}

constexpr LONG absoluteAxis(LONG pixel,int origin,int size) {
    auto offset=int64_t(pixel)-origin;
    if (size<2 || offset<0 || offset>=size) return -1;
    return LONG((offset*65536+32768)/size);
}
static_assert(absoluteAxis(-1920,-1920,3840)==8 && absoluteAxis(1919,-1920,3840)==65527);
static_assert(absoluteAxis(0,-1920,3840)==32776 && absoluteAxis(1920,-1920,3840)==-1);
static_assert([] {
    for (int x=-1080;x<2560;++x)
        if (absoluteAxis(x,-1080,3640)*3640/65536-1080!=x) return false;
    return true;
}());
static_assert(absoluteAxis(0,0,1)==-1);

constexpr INPUT mouseEvent(LONG x,LONG y,DWORD button) {
    INPUT event{};
    event.type=INPUT_MOUSE;
    event.mi.dx=x;
    event.mi.dy=y;
    event.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK|button;
    return event;
}

bool cursorAt(POINT p) {
    POINT current{};
    return GetCursorPos(&current) && std::abs(current.x-p.x)<=1 && std::abs(current.y-p.y)<=1;
}

enum class MouseAction { Hover, Right, Left };
bool sendMouse(HWND window,POINT p,MouseAction action) {
    LONG x=absoluteAxis(p.x,GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_CXVIRTUALSCREEN));
    LONG y=absoluteAxis(p.y,GetSystemMetrics(SM_YVIRTUALSCREEN),GetSystemMetrics(SM_CYVIRTUALSCREEN));
    if (x<0 || y<0 || GetForegroundWindow()!=window || WindowFromPoint(p)!=window) return false;
    if (action==MouseAction::Hover) {
        auto move=mouseEvent(x,y,0);
        return SendInput(1,&move,sizeof(INPUT))==1;
    }
    if (!cursorAt(p)) return false;
    bool right=action==MouseAction::Right;
    INPUT events[]={mouseEvent(x,y,right?MOUSEEVENTF_RIGHTDOWN:MOUSEEVENTF_LEFTDOWN),
                    mouseEvent(x,y,right?MOUSEEVENTF_RIGHTUP:MOUSEEVENTF_LEFTUP)};
    UINT sent=SendInput(2,events,sizeof(INPUT));
    if (sent==1) {
        events[1].mi.dwFlags=right?MOUSEEVENTF_RIGHTUP:MOUSEEVENTF_LEFTUP;
        SendInput(1,&events[1],sizeof(INPUT));
    }
    return sent==2;
}

class Roller final : public PluginSDK::Plugin {
    enum Phase { Idle, Countdown, Starting, Select, ChooseOrb, HoldShift, AimBelt, Apply, Wait } phase=Idle;
    Rules rules;
    int startKey=VK_F8;
    int completed=0, planned=0;
    uint64_t noticeUntil=0;
    std::vector<Target> finished;
    std::vector<Target> preview;
    bool reviewing=false;
    bool startHeld=false;
    int mode=Both, limit=0, spent=0, selected=-1, tab=-1, lockedTab=-1;
    uintptr_t backpack=0;
    RollReceipt receipt;
    uint64_t next=0, deadline=0, area=0, stamp=0, currencyStamp=0;
    int counter=0, amount=0;
    uintptr_t stack=0, storage=0;
    POINT origin{}, destination{};
    int speed=2;
    struct Timing { int hover, select, poll; };
    static constexpr Timing timing[]={{80,100,33},{40,50,24},{25,35,16}};
    bool ownsShift=false;
    int stashId=-1;
    std::string stashHint;
    bool changedTab() const { return lockedTab>=0 && tab>=0 && lockedTab!=tab; }
    static bool shiftEvent(bool down) {
        INPUT event{};
        event.type=INPUT_KEYBOARD;
        event.ki.wVk=VK_LSHIFT;
        event.ki.dwFlags=down?0:KEYEVENTF_KEYUP;
        return SendInput(1,&event,sizeof(INPUT))==1;
    }
    bool releaseShift() {
        if (ownsShift && shiftEvent(false)) ownsShift=false;
        return !ownsShift;
    }
    bool shiftActive() const {
        return ownsShift && (GetAsyncKeyState(VK_LSHIFT)&0x8000);
    }
    Legacy original{};
    std::vector<Target> queue;
    std::vector<Belt> belts;
    Wallet funds[2];
    std::string status;
    int available() const {
        return (mode==Stash?0:funds[Bag].total)+(mode==Bag?0:funds[Stash].total);
    }
    static std::string describe(const Legacy& values) {
        std::string text;
        for (auto v:values) {
            if (!text.empty()) text+=" / ";
            auto name=nameOf(v);
            if (name.empty()) text+="Legacy #"+std::to_string(v);
            else text+=name;
        }
        return text;
    }
    void scanBatch(Snapshot& bag,uint64_t now) {
        std::vector<Target> candidates;
        for (auto& belt:belts) {
            if (!belt.readable || (belt.eligible && rules.decide(belt.values)==roller::Unknown)) {
                reviewing=false;
                status="Жду данные всех поясов";
                return;
            }
            if (belt.eligible && rules.decide(belt.values)==Roll) candidates.push_back(belt.target);
        }
        if (!reviewing || preview!=candidates) {
            reviewing=true; preview=candidates; stamp=bag.ScanStamp;
            return;
        }
        for (auto& target:finished) {
            auto it=std::ranges::find(belts,target,&Belt::target);
            if (it==belts.end() || !it->eligible || rules.decide(it->values)==Roll)
                return stop("Результат пояса изменился при сверке");
        }
        if (candidates.empty()) return stop(completed?"Все пояса готовы":belts.empty()?"В рюкзаке нет Mageblood":"Нет поясов для ролла");
        queue=std::move(candidates);
        planned=completed+int(queue.size());
        area=bag.AreaChangeCounter; backpack=bag.Value.Address;
        phase=Select; deadline=now+10000;
    }
    void finishBelt(uint64_t now) {
        finished.push_back(queue.front());
        queue.erase(queue.begin());
        ++completed;
        if (queue.empty()) {
            phase=Starting; reviewing=false; deadline=now+10000;
            status="Финальная проверка поясов";
        }
    }
    void stop(std::string why) {
        if (phase==HoldShift || phase==AimBelt || phase==Apply || phase==Wait) why+=". Проверьте курсор";
        if (!releaseShift()) why+=". Нажмите и отпустите левый Shift";
        noticeUntil=GetTickCount64()+6000; phase=Idle; status=why; queue.clear();
    }
    void requestStart(bool fromButton) {
        if (!ctx()->Game.IsInGame()) return stop("Войдите в игру");
        if (limit<0) return stop("Лимит не может быть отрицательным");
        phase=Countdown;
        deadline=GetTickCount64()+(fromButton?5000:0);
        status="Закройте меню и вернитесь в игру. F9 — отмена";
    }
    void start() {
        spent=completed=planned=0; finished.clear(); reviewing=false; backpack=0; next=0; lockedTab=stashId=-1; status="Ожидание свежего снимка";
        phase=Starting; deadline=GetTickCount64()+4000; stamp=ctx()->Inventory.ReadSnapshot(1).ScanStamp;
        ctx()->Inventory.Scan(-1);
    }
    void refresh() {
        auto& inv=ctx()->Inventory;
        funds[Bag]=wallet(inv.ReadSnapshot(1)); funds[Stash]={}; tab=-1;
        stashHint.clear();
        if (mode!=Bag || phase==Idle) {
            auto tabs=ctx()->Game.EnumerateStashTabs(PluginSDK::StashDomain::Own);
            if (!tabs.IsOpen()) stashHint="Откройте личную валютную вкладку";
            else {
                for (auto& t:tabs.Tabs) if (t.IsActive==1) tab=t.Index;
                if (stashId>=0 && phase!=Idle) {
                    funds[Stash]=wallet(inv.ReadSnapshot(stashId));
                } else {
                    stashHint="На открытой вкладке не найдены Divine Orb";
                    for (auto& v:inv.GetAll()) {
                        if (!possibleStorage(v,inv.GetName(v.InventoryId))) continue;
                        auto w=wallet(inv.ReadSnapshot(v.InventoryId));
                        if (!w.snap.Ready || !w.total || w.snap.AreaChangeCounter!=funds[Bag].snap.AreaChangeCounter) continue;
                        if (!w.stack.Address) {
                            if (!funds[Stash].total) stashHint="Fixer не видит позицию Divine Orb на вкладке";
                            continue;
                        }
                        if (funds[Stash].total) {
                            funds[Stash]={}; stashHint="Видно несколько источников. Оставьте открытой только валютную вкладку";
                            break;
                        }
                        funds[Stash]=std::move(w);
                        stashHint.clear();
                    }
                }
            }
        }
        belts.clear();
        for (auto& i:funds[Bag].snap.Value.Items) {
            if (!queue.empty() && (i.SlotX!=queue.front().x || i.SlotY!=queue.front().y)) continue;
            if (i.Address && (i.UniqueName=="Mageblood" || i.UniqueName=="Волшебная кровь"))
                belts.push_back(inspect(i,inv.ReadItemMods(i.Address)));
        }
        std::ranges::sort(belts,{},[](const Belt& b){return std::pair(b.target.y,b.target.x);});
        inv.Scan(mode==Bag && phase!=Idle?1:-1);
    }
    void advance(HWND window,uint64_t now) {
        auto& bag=funds[Bag].snap;
        if (!bag.Ready && (phase==Wait || phase==Starting)) return;
        if (!bag.Ready || !bag.Value.Grid.Valid || !bag.Value.Address) return stop("Откройте рюкзак");
        if (bag.ScanStamp==stamp) return;
        if (phase==Starting) {
            if (backpack && (bag.AreaChangeCounter!=area || bag.Value.Address!=backpack)) return stop("Рюкзак изменился");
            scanBatch(bag,now);
            return;
        }
        if (bag.AreaChangeCounter!=area) return stop("Сменилась зона");
        if (queue.empty()) return stop("Готово: нет поясов для ролла");
        if (bag.Value.Address!=backpack) return stop("Рюкзак изменился");
        if (phase==Wait) {
            auto& w=funds[selected];
            if (selected==Stash && changedTab()) return stop("Вкладка изменилась");
            if (!w.snap.Ready || w.snap.ScanStamp==currencyStamp) return;
            if (w.snap.Value.Address!=storage || w.snap.AreaChangeCounter!=area) return stop("Источник изменился");
            auto& current=queue.front();
            auto result=std::ranges::find_if(belts,[&](const Belt& belt) {
                return belt.target.x==current.x && belt.target.y==current.y;
            });
            if (result==belts.end() || !result->eligible || rules.decide(result->values)==roller::Unknown) return;
            if (result->target.address!=current.address && std::ranges::find(bag.Value.Items,current.address,&Item::Address)!=bag.Value.Items.end())
                return stop("Пояс переместился");
            bool updated=bag.Value.ServerRequestCounter!=counter || result->values!=original || result->target.address!=current.address;
            status=w.total==amount?"Жду расход Divine Orb":!updated?"Жду обновление Mageblood":"Сверяю результат";
            if (!receipt.accept(bag.ScanStamp,result->target.address,result->values,amount,w.total,updated)) return;
            ++spent;
            current=result->target;
            phase=Select;
            if (rules.decide(result->values)!=Roll) finishBelt(now);
            if (!queue.empty() && limit>0 && spent>=limit) return stop("Лимит исчерпан");
            if (queue.empty() || !w.total) {
                if (!releaseShift()) return stop("Не удалось отпустить Shift");
                next=now+timing[speed].select;
            }
            stamp=bag.ScanStamp;
            deadline=now+10000;
            return;
        }
        auto b=std::ranges::find(belts,queue.front(),&Belt::target);
        if (b==belts.end() || !b->eligible || rules.decide(b->values)==roller::Unknown) return stop("Цель изменилась или недоступна");
        if (phase==Apply || phase==AimBelt || phase==HoldShift || phase==ChooseOrb) {
            auto& w=funds[selected];
            if (selected==Stash && changedTab()) return stop("Вкладка изменилась");
            if (!w.snap.Ready || w.snap.Value.Address!=storage || w.snap.AreaChangeCounter!=area) return stop("Источник недоступен");
            if (w.snap.ScanStamp==currencyStamp) return;
            if (w.total!=amount || b->values!=original || bag.Value.ServerRequestCounter!=counter) return stop("Изменение перед применением");
        }
        if (rules.decide(b->values)!=Roll) { finishBelt(now); return; }
        auto item=std::ranges::find(bag.Value.Items,b->target.address,&Item::Address);
        POINT target{};
        if (item==bag.Value.Items.end() || !center(window,bag,*item,target)) return stop("Пояс не виден");
        if (phase==Select) {
            int chosen=source(mode,funds[Bag].total,funds[Stash].total,spent,limit);
            if (ownsShift && chosen!=selected) return stop("Источник валюты изменился");
            selected=chosen;
            if (selected<0) {
                if (limit>0 && spent>=limit) return stop("Лимит исчерпан");
                if (mode!=Bag && !stashHint.empty()) return stop(stashHint);
                return stop("Divine Orb закончились");
            }
            auto& w=funds[selected];
            POINT from{};
            if (!w.snap.Ready || !w.snap.Value.Address || w.snap.AreaChangeCounter!=area) return stop("Источник недоступен");
            if (selected==Stash) {
                if (changedTab() || (stashId>=0 && stashId!=w.snap.Value.InventoryId)) return stop("Вкладка сменилась");
                if (tab>=0) lockedTab=tab;
                stashId=w.snap.Value.InventoryId;
            }
            if (ownsShift) {
                if (!shiftActive() || !cursorAt(destination)) return stop("Курсор сдвинулся или Shift отпущен");
                if (storage!=w.snap.Value.Address || w.total!=amount-1) return stop("Изменился источник или общий запас Divine Orb");
            } else {
                if (!w.stack.Address || !center(window,w.snap,w.stack,from)) return stop("Не видна стопка сфер");
                if (from.x==target.x && from.y==target.y) return stop("Координаты сферы и пояса совпали");
                origin=from;
                stack=w.stack.Address;
            }
            bool samePoint=target.x==destination.x && target.y==destination.y;
            storage=w.snap.Value.Address; amount=w.total; original=b->values;
            counter=bag.Value.ServerRequestCounter; destination=target;
            if (ownsShift) {
                if (!samePoint && !sendMouse(window,target,MouseAction::Hover)) return stop("Не удалось перейти к следующему поясу");
                phase=Apply; status="Следующий ролл";
                if (samePoint) { next=now; return; }
            } else {
                if (!sendMouse(window,origin,MouseAction::Hover)) return stop("Не удалось навести курсор на сферу");
                phase=ChooseOrb; status="Наведение на Divine Orb";
            }
        } else {
            if (target.x!=destination.x || target.y!=destination.y) return stop("Пояс переместился");
            if (phase==ChooseOrb) {
                auto& w=funds[selected];
                POINT from{};
                auto orb=std::ranges::find(w.snap.Value.Items,stack,&Item::Address);
                if (orb==w.snap.Value.Items.end() || !divine(*orb) || !center(window,w.snap,*orb,from) || from.x!=origin.x || from.y!=origin.y)
                    return stop("Стопка сфер переместилась");
                if (!sendMouse(window,origin,MouseAction::Right)) {
                    if (GetForegroundWindow()!=window) return stop("ПКМ: игра потеряла фокус");
                    if (WindowFromPoint(origin)!=window) return stop("ПКМ: сферу перекрывает другое окно");
                    if (!cursorAt(origin)) return stop("ПКМ не отправлен: курсор сместился со сферы");
                    return stop("Windows не приняла полный ПКМ. Проверьте курсор");
                }
                phase=HoldShift; status="Выбор Divine Orb";
            } else if (phase==HoldShift) {
                if (!cursorAt(origin) || GetForegroundWindow()!=window || (GetAsyncKeyState(VK_SHIFT)&0x8000) || !shiftEvent(true))
                    return stop("Не удалось зажать Shift");
                ownsShift=true; phase=AimBelt; status="Удержание Shift";
            } else if (phase==AimBelt) {
                if (!cursorAt(origin) || !sendMouse(window,target,MouseAction::Hover)) return stop("Не удалось навести курсор на пояс");
                phase=Apply; status="Наведение на Mageblood";
            } else if (phase==Apply) {
                if (!shiftActive() || !sendMouse(window,target,MouseAction::Left)) return stop("Применение прервано");
                receipt={};
                phase=Wait; status="Ожидание результата ролла";
            }
        }
        stamp=bag.ScanStamp; currencyStamp=funds[selected].snap.ScanStamp;
        auto sentAt=GetTickCount64();
        const auto& t=timing[speed];
        next=sentAt+(phase==Wait?t.poll:phase==HoldShift || phase==AimBelt?t.select:t.hover);
        deadline=sentAt+(phase==Wait?10000:3500);
    }
public:
    ~Roller() override { releaseShift(); }
    const char* GetName() const override { return "Mageblood Roller"; }
    void OnEnable(bool) override {
        startHeld=true;
        if (DirectoryPath().empty()) return;
        auto file=DirectoryPath()/L"config"/L"roller.ini";
        int key=GetPrivateProfileIntW(L"Roller",L"StartKey",VK_F8,file.c_str());
        if (key>=VK_MBUTTON && key<=0xfe && key!=VK_F9 && !(key>=VK_LSHIFT && key<=VK_RMENU)) startKey=key;
    }
    void SaveSettings() override {
        if (DirectoryPath().empty()) return;
        auto folder=DirectoryPath()/L"config";
        std::error_code ec;
        std::filesystem::create_directories(folder,ec);
        if (ec || !WritePrivateProfileStringW(L"Roller",L"StartKey",std::to_wstring(startKey).c_str(),(folder/L"roller.ini").c_str()))
            status="Не удалось сохранить клавишу. Она действует до перезапуска";
    }
    void OnDisable() override { stop("Отключено"); }
    void DrawUI() override {
        auto now=GetTickCount64();
        if (phase==Idle && ownsShift && !releaseShift()) return;
        if (!ctx()->ImGuiContext) {
            if (phase!=Idle) stop("Окно Fixer недоступно");
            return;
        }
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        bool capture=PluginUi::IsCapturingHotkey();
        bool held=startKey && (GetAsyncKeyState(startKey)&0x8000);
        bool pressed=held && !startHeld && !capture; startHeld=held || capture;
        HWND window=ctx()->Game.GetGameWindow();
        bool active=window && window==GetForegroundWindow() && ctx()->Game.IsInGame();
        if (pressed && active && phase==Idle) requestStart(ctx()->Game.IsMenuVisible());
        if (phase!=Idle) {
            if (GetAsyncKeyState(VK_F9)&0x8000) return stop("Остановлено по F9");
            if (phase==Countdown && now<deadline) return;
            if (!active) return stop("Игра не в фокусе. Вернитесь в игру и запустите снова");
            if (ctx()->Game.IsMenuVisible()) return stop("Закройте меню Fixer и повторите запуск горячей клавишей");
            if (phase==Countdown) start();
            if (ownsShift ? !shiftActive() : (GetAsyncKeyState(VK_SHIFT)&0x8000)!=0) return stop("Изменилось состояние Shift");
            for (int key:{VK_RSHIFT,VK_CONTROL,VK_MENU,VK_LBUTTON,VK_RBUTTON}) if (GetAsyncKeyState(key)&0x8000) return stop("Вмешательство пользователя");
            if (now>deadline) return stop("Таймаут: "+status);
        }
        if ((phase!=Idle || now<noticeUntil) && active && !ctx()->Game.IsMenuVisible()) {
            auto draw=ImGui::GetForegroundDrawList();
            std::string line="Mageblood  "+std::to_string(completed)+"/"+std::to_string(planned)+"   Divine: "+std::to_string(spent)+"   "+status;
            if (phase!=Idle) line+="   F9 — стоп";
            auto size=ImGui::CalcTextSize(line.c_str());
            draw->AddRectFilled({12,80},{32+size.x,96+size.y},IM_COL32(0,0,0,210),5);
            draw->AddText({22,88},IM_COL32(255,230,155,255),line.c_str());
        }
        if (now<next || !ctx()->Game.IsInGame()) return;
        next=now+(phase==Idle?750:timing[speed].poll);
        refresh();
        if (phase!=Idle) advance(window,now);
    }
    bool WantsOverlay() const override { return phase!=Idle || GetTickCount64()<noticeUntil; }
    void DrawSettings() override {
        if (!ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        ImGui::Text("Divine Orb: рюкзак %d | вкладка %d | потрачено %d",funds[0].total,funds[1].total,spent);
        ImGui::BeginDisabled(phase!=Idle);
        ImGui::Combo("Источник",&mode,"Рюкзак\0Валютная вкладка\0Оба (сначала валютная вкладка)\0");
        if (mode!=Bag && !stashHint.empty()) ImGui::TextWrapped("%s",stashHint.c_str());
        ImGui::Combo("Скорость",&speed,"Медленно\0Нормально\0Быстро\0");
        ImGui::InputInt("Лимит (0 = без лимита)",&limit);
        ImGui::TextUnformatted("Клавиша запуска"); ImGui::SameLine();
        int key=startKey;
        if (PluginUi::HotkeyCapture("##startKey",&key,"Нажмите и выберите клавишу",false)) {
            if (key==VK_F9 || key==VK_RBUTTON || key==VK_LBUTTON || (key>=VK_LSHIFT && key<=VK_RMENU))
                status="Эта клавиша зарезервирована. Выберите другую";
            else { startKey=key; status.clear(); SaveSettings(); }
        }
        if (!limit) ImGui::Text("Без лимита. Доступно: %d Divine Orb",available());

        if (ImGui::Button("Старт через 5 секунд")) requestStart(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Стоп (F9)")) stop("Остановлено");
        if (phase==Idle) ImGui::TextWrapped("%s","После старта закройте меню Fixer и оставьте рюкзак открытым.");
        if (phase==Countdown) ImGui::Text("До запуска: %d с",int((deadline-(std::min)(deadline,uint64_t(GetTickCount64()))+999)/1000));
        if (!status.empty()) ImGui::TextWrapped("%s%s",phase==Idle?"Последнее действие: ":"",status.c_str());
        ImGui::Separator();
        for (auto& b:belts) {
            auto r=rules.decide(b.values);
            std::string label=!b.readable?"Чтение":!b.eligible?"Пропуск":r==roller::Unknown?"Нет данных":r==Exception?"Исключение":r==Keep?"Готов":"Ролл";
            ImGui::TextWrapped("Ряд %d, столбец %d — %s  %s",b.target.y+1,b.target.x+1,label.c_str(),
                b.eligible && r!=roller::Unknown?describe(b.values).c_str():"");
        }
        if (ImGui::CollapsingHeader("Исключения для комбинаций")) {
            ImGui::BeginDisabled(phase!=Idle);
            ImGui::TextWrapped("Сохранить точный набор из четырёх Legacy на время сеанса. Порядок не важен, повторы учитываются. По умолчанию исключений нет.");
            int id=0;
            for (auto& b:belts) if (b.eligible && rules.decide(b.values)==Roll) {
                ImGui::PushID(++id);
                if (ImGui::Button("Оставлять")) rules.allow(b.values);
                ImGui::SameLine(); ImGui::TextUnformatted(describe(b.values).c_str());
                ImGui::PopID();
            }
            for (auto it=rules.exceptions.begin(); it!=rules.exceptions.end();) {
                ImGui::PushID(++id);
                bool remove=ImGui::Button("Убрать");
                ImGui::SameLine(); ImGui::TextUnformatted(describe(*it).c_str());
                ImGui::PopID();
                if (remove) it=rules.exceptions.erase(it); else ++it;
            }
            ImGui::EndDisabled();
        }
        if (ImGui::CollapsingHeader("Технические данные"))
            for (auto& b:belts) ImGui::TextWrapped("%s",b.raw.c_str());
    }
};
}
extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new Roller; }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("MagebloodRoller","Mageblood Roller","0.3.2","Nik","Sequential Mageblood rerolls with a shared Divine Orb budget.")
