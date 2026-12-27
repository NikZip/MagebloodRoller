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
    std::string raw;
};
struct Wallet {
    int total=0;
    Item stack{};
    Snapshot snap{};
};

Belt inspect(const Item& i, const PluginSDK::ItemMods& mods) {
    Belt b{{i.Address,i.SlotX,i.SlotY}};
    if (!mods.Valid || mods.Rarity!=3 || !mods.IsIdentified || mods.IsCorrupted || mods.IsMirrored) return b;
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

Wallet wallet(Snapshot snap) {
    Wallet w;
    w.snap=std::move(snap);
    for (auto& i:w.snap.Value.Items) {
        if (i.BaseTypeName!="Divine Orb" && i.BaseTypeName!="Божественная сфера") continue;
        if (!i.Address || i.StackCount<=0) continue;
        if (!w.total) w.stack=i;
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
    return LONG((offset*65535+(size-1)/2)/(size-1));
}
static_assert(absoluteAxis(-1920,-1920,3840)==0 && absoluteAxis(1919,-1920,3840)==65535);
static_assert(absoluteAxis(0,-1920,3840)==32776 && absoluteAxis(1920,-1920,3840)==-1);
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
    return GetCursorPos(&current) && current.x==p.x && current.y==p.y;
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
    enum Phase { Idle, Countdown, Starting, Select, ChooseOrb, AimBelt, Apply, Wait } phase=Idle;
    static constexpr Reject reject{9,10,14};
    int startKey=VK_F8;
    static_assert(decide({10,3,14,13},reject)==Roll);
    static_assert(decide({5,9,10,3},reject)==Roll);
    static_assert(decide({5,3,13,3},reject)==Keep);
    bool checked=false, unlimited=false, startHeld=false;
    int mode=Bag, limit=1, spent=0, selected=-1, tab=-1, lockedTab=-1;
    uint64_t next=0, deadline=0, area=0, stamp=0, currencyStamp=0;
    int counter=0, amount=0;
    uintptr_t stack=0, storage=0;
    POINT origin{}, destination{};
    int speed=1;
    static constexpr int delayMs[]={450,250,125};
    Legacy original{};
    std::vector<Target> queue;
    std::vector<Belt> belts;
    Wallet funds[2];
    std::string status;
    int available() const {
        return (mode==Stash?0:funds[Bag].total)+(mode==Bag?0:funds[Stash].total);
    }
    const char* blocked() const {
        if (!ctx()->Game.IsInGame()) return "Войдите в игру";
        if (!funds[Bag].snap.Ready) return "Откройте рюкзак и дождитесь чтения предметов";
        if (belts.empty()) return "Положите Mageblood в рюкзак";
        bool any=false;
        for (auto& b:belts) if (b.eligible) {
            auto result=decide(b.values,reject);
            if (result==roller::Unknown) return "Не удалось прочитать пояс. Откройте рюкзак заново";
            any|=result==Roll;
        }
        if (!any) return "Нет поясов для ролла";
        if (!available()) return mode==Bag?"Положите Divine Orb в рюкзак":"Откройте личную валютную вкладку с Divine Orb";
        if (!unlimited && limit<=0) return "Укажите положительный лимит";
        if (!checked) return "Подтвердите расход Divine Orb, чтобы начать";
        return nullptr;
    }
    void stop(std::string why) {
        if (phase==AimBelt || phase==Apply || phase==Wait) why+=". Проверьте курсор: снимите сферу правой кнопкой";
        phase=Idle; status=why; queue.clear();
    }
    void requestStart(bool fromButton) {
        if (auto reason=blocked()) return stop(reason);
        phase=Countdown;
        deadline=GetTickCount64()+(fromButton?5000:0);
        status="Закройте меню и вернитесь в игру. F9 — отмена";
    }
    void start() {
        spent=0; lockedTab=-1; status="Ожидание свежего снимка";
        phase=Starting; deadline=GetTickCount64()+4000; stamp=ctx()->Inventory.ReadSnapshot(1).ScanStamp;
        ctx()->Inventory.Scan(-1);
    }
    void refresh() {
        auto& inv=ctx()->Inventory;
        funds[Bag]=wallet(inv.ReadSnapshot(1)); funds[Stash]={}; tab=-1;
        auto tabs=ctx()->Game.EnumerateStashTabs(PluginSDK::StashDomain::Own);
        if (tabs.Status>=0) for (auto& t:tabs.Tabs) if (t.IsActive==1) tab=t.Index;
        if (tab>=0) for (auto& v:inv.GetAll()) {
            auto name=inv.GetName(v.InventoryId);
            if (!name || !std::string_view(name).starts_with("Stash") || v.InventoryId==PSDK_INVENTORY_ID_GUILD_STASH) continue;
            auto w=wallet(inv.ReadSnapshot(v.InventoryId));
            if (!w.snap.Ready || !w.total || !w.stack.ScreenValid) continue;
            if (funds[Stash].total) { funds[Stash]={}; break; }
            funds[Stash]=std::move(w);
        }
        belts.clear();
        for (auto& i:funds[Bag].snap.Value.Items) if (i.Address && (i.UniqueName=="Mageblood" || i.UniqueName=="Волшебная кровь"))
            belts.push_back(inspect(i,inv.ReadItemMods(i.Address)));
        std::ranges::sort(belts,{},[](const Belt& b){return std::pair(b.target.y,b.target.x);});
        inv.Scan(-1);
    }
    void advance(HWND window,uint64_t now) {
        auto& bag=funds[Bag].snap;
        if (!bag.Ready || !bag.Value.Grid.Valid || !bag.Value.Address || bag.Value.ServerRequestCounter<=0) return stop("Нет свежей сетки или счётчика инвентаря (Fixer 426+)");
        if (bag.ScanStamp==stamp) return;
        if (phase==Starting) {
            area=bag.AreaChangeCounter;
            for (auto& b:belts) if (b.eligible) {
                auto r=decide(b.values,reject);
                if (r==roller::Unknown) return stop("Не распознаны все четыре Legacy");
                if (r==Roll) queue.push_back(b.target);
            }
            phase=Select;
        }
        if (bag.AreaChangeCounter!=area) return stop("Сменилась зона");
        if (queue.empty()) return stop("Готово: нет поясов для ролла");
        auto b=std::ranges::find(belts,queue.front(),&Belt::target);
        if (b==belts.end() || !b->eligible || decide(b->values,reject)==roller::Unknown) return stop("Цель изменилась или недоступна");
        if (phase==Wait || phase==Apply || phase==AimBelt || phase==ChooseOrb) {
            auto& w=funds[selected];
            if (selected==Stash && tab!=lockedTab) return stop("Вкладка изменилась");
            if (!w.snap.Ready || w.snap.Value.Address!=storage || w.snap.AreaChangeCounter!=area) return stop("Источник недоступен");
            if (w.snap.ScanStamp==currencyStamp) return;
            if (phase==Wait) {
                if (!confirmed(counter,bag.Value.ServerRequestCounter,amount,w.total,true)) return;
                ++spent; phase=Select; stamp=bag.ScanStamp; deadline=now+3000;
                if (decide(b->values,reject)==Keep) queue.erase(queue.begin());
                if (queue.empty()) return stop("Все пояса готовы");
                if (!unlimited && spent>=limit) return stop("Лимит исчерпан");
                return;
            }
            if (w.total!=amount || w.stack.Address!=stack || b->values!=original || bag.Value.ServerRequestCounter!=counter) return stop("Изменение перед применением");
        }
        if (decide(b->values,reject)==Keep) { queue.erase(queue.begin()); return; }
        auto item=std::ranges::find(bag.Value.Items,b->target.address,&Item::Address);
        POINT target{};
        if (item==bag.Value.Items.end() || !center(window,bag,*item,target)) return stop("Пояс не виден");
        if (phase==Select) {
            selected=source(mode,funds[Bag].total,funds[Stash].total,spent,unlimited?0:limit);
            if (selected<0) return stop("Нет доступных Divine Orb или исчерпан лимит");
            auto& w=funds[selected];
            POINT from{};
            if (!w.snap.Ready || !w.snap.Value.Address || w.snap.AreaChangeCounter!=area || !center(window,w.snap,w.stack,from)) return stop("Не видна стопка сфер");
            if (selected==Stash) {
                if (lockedTab>=0 && tab!=lockedTab) return stop("Вкладка сменилась");
                lockedTab=tab;
            }
            stack=w.stack.Address; storage=w.snap.Value.Address; amount=w.total; original=b->values;
            counter=bag.Value.ServerRequestCounter; destination=target; origin=from;
            if (from.x==target.x && from.y==target.y) return stop("Координаты сферы и пояса совпали");
            if (!sendMouse(window,origin,MouseAction::Hover)) return stop("Не удалось навести курсор на сферу");
            phase=ChooseOrb; status="Наведение на Divine Orb";
        } else {
            if (target.x!=destination.x || target.y!=destination.y) return stop("Пояс переместился");
            if (phase==ChooseOrb) {
                auto& w=funds[selected];
                POINT from{};
                if (!center(window,w.snap,w.stack,from) || from.x!=origin.x || from.y!=origin.y)
                    return stop("Стопка сфер переместилась");
                if (!sendMouse(window,origin,MouseAction::Right)) return stop("Не удалось выбрать сферу");
                phase=AimBelt; status="Выбор Divine Orb";
            } else if (phase==AimBelt) {
                if (!cursorAt(origin) || !sendMouse(window,target,MouseAction::Hover)) return stop("Не удалось навести курсор на пояс");
                phase=Apply; status="Наведение на Mageblood";
            } else if (phase==Apply) {
                if (!sendMouse(window,target,MouseAction::Left)) return stop("Применение прервано");
                phase=Wait; status="Ожидание подтверждения расхода";
            }
        }
        stamp=bag.ScanStamp; currencyStamp=funds[selected].snap.ScanStamp;
        auto sentAt=GetTickCount64();
        next=sentAt+delayMs[speed];
        deadline=sentAt+(phase==Wait?10000:3500);
    }
public:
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
    void OnDisable() override { stop("Отключено"); checked=false; }
    void DrawUI() override {
        auto now=GetTickCount64();
        if (!ctx()->ImGuiContext) return;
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
            for (int key:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LBUTTON,VK_RBUTTON}) if (GetAsyncKeyState(key)&0x8000) return stop("Вмешательство пользователя");
            if (now>deadline) return stop("Таймаут. Проверьте результат вручную");
        }
        if (now<next || !ctx()->Game.IsInGame()) return;
        next=now+(phase==Idle?750:250);
        refresh();
        if (phase!=Idle) advance(window,now);
    }
    void DrawSettings() override {
        if (!ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        ImGui::TextWrapped("Роллим только пояса с Ruby, Sapphire или Topaz. Остальные не трогаем.");
        ImGui::Text("Divine Orb: рюкзак %d | вкладка %d | потрачено %d",funds[0].total,funds[1].total,spent);
        ImGui::BeginDisabled(phase!=Idle);
        if (ImGui::Combo("Источник",&mode,"Рюкзак\0Валютная вкладка\0Оба (сначала рюкзак)\0")) checked=false;
        ImGui::Combo("Скорость",&speed,"Медленно\0Нормально\0Быстро\0");
        if (ImGui::Checkbox("Без лимита",&unlimited)) checked=false;
        if (!unlimited && ImGui::InputInt("Лимит на партию",&limit)) checked=false;
        ImGui::TextUnformatted("Клавиша запуска"); ImGui::SameLine();
        int key=startKey;
        if (PluginUi::HotkeyCapture("##startKey",&key,"Нажмите и выберите клавишу",false)) {
            if (key==VK_F9 || key==VK_RBUTTON || key==VK_LBUTTON || (key>=VK_LSHIFT && key<=VK_RMENU))
                status="Эта клавиша зарезервирована. Выберите другую";
            else { startKey=key; status.clear(); SaveSettings(); }
        }
        ImGui::Text("На партию: до %d Divine Orb из доступных сейчас",unlimited?available():(std::max)(0,(std::min)(limit,available())));
        if (ImGui::Checkbox("Разрешить расход Divine Orb",&checked)) status.clear();
        auto reason=blocked();
        ImGui::BeginDisabled(reason!=nullptr);
        if (ImGui::Button("Старт через 5 секунд")) requestStart(true);
        ImGui::EndDisabled(); ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Стоп (F9)")) stop("Остановлено");
        if (phase==Idle) ImGui::TextWrapped("%s",reason?reason:"После старта закройте меню Fixer и оставьте рюкзак открытым.");
        if (phase==Countdown) ImGui::Text("До запуска: %d с",int((deadline-(std::min)(deadline,uint64_t(GetTickCount64()))+999)/1000));
        if (!status.empty()) ImGui::TextWrapped("%s%s",phase==Idle?"Последнее действие: ":"",status.c_str());
        ImGui::Separator();
        for (auto& b:belts) {
            auto r=decide(b.values,reject);
            std::string label=!b.eligible?"Пропуск":r==roller::Unknown?"Нет данных":r==Keep?"Готов":"Ролл:";
            if (b.eligible && r==Roll) for (int v:b.values) {
                if (v==9) label+=" Ruby";
                if (v==10) label+=" Sapphire";
                if (v==14) label+=" Topaz";
            }
            ImGui::Text("Ряд %d, столбец %d — %s",b.target.y+1,b.target.x+1,label.c_str());
        }
        if (ImGui::CollapsingHeader("Технические данные"))
            for (auto& b:belts) ImGui::TextWrapped("%s",b.raw.c_str());
    }
};
}
extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new Roller; }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("MagebloodRoller","Mageblood Roller","0.1.2","Nik","Sequential Mageblood rerolls with a shared Divine Orb budget.")
