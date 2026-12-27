#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"
#include "Roll.h"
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

bool click(HWND window,POINT p,bool right) {
    if (GetForegroundWindow()!=window || !SetCursorPos(p.x,p.y)) return false;
    POINT now{};
    if (!GetCursorPos(&now) || now.x!=p.x || now.y!=p.y || WindowFromPoint(p)!=window || GetForegroundWindow()!=window) return false;
    INPUT events[2]{};
    events[0].type=events[1].type=INPUT_MOUSE;
    events[0].mi.dwFlags=right?MOUSEEVENTF_RIGHTDOWN:MOUSEEVENTF_LEFTDOWN;
    events[1].mi.dwFlags=right?MOUSEEVENTF_RIGHTUP:MOUSEEVENTF_LEFTUP;
    UINT sent=SendInput(2,events,sizeof(INPUT));
    if (sent==1) SendInput(1,&events[1],sizeof(INPUT));
    return sent==2;
}

class Roller final : public PluginSDK::Plugin {
    enum Phase { Idle, Starting, Select, Apply, Wait } phase=Idle;
    Reject reject{-1,-1,-1};
    bool checked=false, unlimited=false, startHeld=false;
    int mode=Bag, limit=10, spent=0, selected=-1, tab=-1, lockedTab=-1;
    uint64_t next=0, deadline=0, area=0, stamp=0, currencyStamp=0;
    int counter=0, amount=0;
    uintptr_t stack=0, storage=0;
    POINT destination{};
    Legacy original{};
    std::vector<Target> queue;
    std::vector<Belt> belts;
    Wallet funds[2];
    std::string status="Просмотр. F8 — старт, F9 — стоп";
    void stop(std::string why) {
        if (phase==Apply) why+=". Проверьте курсор: снимите сферу правой кнопкой";
        phase=Idle; status=why; queue.clear();
    }
    void start() {
        if (!checked || !valid(reject) || (!unlimited && limit<=0)) return stop("Проверьте индексы и лимит");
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
        if (phase==Wait || phase==Apply) {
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
            counter=bag.Value.ServerRequestCounter; destination=target;
            if (!click(window,from,true)) return stop("Не удалось выбрать сферу");
            phase=Apply; status="Выбрана сфера";
        } else {
            if (target.x!=destination.x || target.y!=destination.y || !click(window,target,false)) return stop("Применение прервано");
            phase=Wait; status="Ожидание подтверждения расхода";
        }
        stamp=bag.ScanStamp; currencyStamp=funds[selected].snap.ScanStamp; deadline=now+3500;
    }
public:
    const char* GetName() const override { return "Mageblood Roller"; }
    void OnDisable() override { stop("Отключено"); checked=false; }
    void DrawUI() override {
        auto now=GetTickCount64();
        bool held=(GetAsyncKeyState(VK_F8)&0x8000)!=0;
        bool pressed=held && !startHeld; startHeld=held;
        HWND window=ctx()->Game.GetGameWindow();
        bool active=window && window==GetForegroundWindow() && ctx()->Game.IsInGame();
        if (pressed && active && phase==Idle) start();
        if (phase!=Idle) {
            if (!active || (GetAsyncKeyState(VK_F9)&0x8000)) return stop("Остановлено");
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
        ImGui::TextWrapped("%s",status.c_str());
        ImGui::Text("Divine Orb: рюкзак %d / вкладка %d | Расход: %d",funds[0].total,funds[1].total,spent);
        if (!queue.empty()) ImGui::Text("Цель [%d,%d], осталось %d",queue.front().x,queue.front().y,int(queue.size()));
        ImGui::BeginDisabled(phase!=Idle);
        ImGui::Combo("Источник",&mode,"Рюкзак\0Валютная вкладка\0Оба\0");
        ImGui::Checkbox("Без лимита",&unlimited);
        if (!unlimited) ImGui::InputInt("Лимит на партию",&limit);
        if (ImGui::InputInt3("Ruby / Sapphire / Topaz",reject.data())) checked=false;
        ImGui::TextWrapped("Сверьте индексы с подсказками игры. -1 = неизвестно. F8 — запуск в игре, F9 — стоп.");
        ImGui::Checkbox("Проверил индексы и источник",&checked);
        ImGui::EndDisabled();
        if (ImGui::Button("Стоп")) stop("Остановлено");
        for (auto& b:belts) {
            auto& v=b.values;
            auto r=decide(v,reject);
            ImGui::Text("[%d,%d] %d / %d / %d / %d : %s",b.target.x,b.target.y,v[0],v[1],v[2],v[3],!b.eligible?"пропуск":r==roller::Unknown?"проверить":r==Roll?"ролл":"готов");
            ImGui::TextWrapped("%s",b.raw.c_str());
        }
    }
};
}
extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new Roller; }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("MagebloodRoller","Mageblood Roller","0.1.0","Nik","Sequential Mageblood rerolls with a shared Divine Orb budget.")
