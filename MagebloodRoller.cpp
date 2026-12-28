#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"
#include "Roll.h"
#include "Trade.h"
#include "Session.h"
#include "TradeHistory.h"
#include "SalesSync.h"
#include "plugin_sdk/PluginUi.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <tuple>
#include <string_view>

namespace {
using namespace roller;
using Item = PluginSDK::InventoryItem;
using Snapshot = PluginSDK::InventorySnapshot;
struct Sale {
    std::string date;
    Legacy combo{};
    double amount=0;
    double base=0;
    std::string unit;
};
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
    int effect=-1;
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
        if (m.StatKey=="local_unique_mages_legacy_effect_+%_per_duplicate_mages_legacy" &&
            m.Value0>=25 && m.Value0<=50 && std::floor(m.Value0)==m.Value0) b.effect=int(m.Value0);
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

std::string describeValues(const int* values,int count) {
    std::string text;
    for (int i=0;i<count;++i) {
        if (!text.empty()) text+=" / ";
        auto name=nameOf(values[i]);
        if (name.empty()) text+="Legacy #"+std::to_string(values[i]);
        else text+=name;
    }
    return text;
}
std::string describeLegacy(const Legacy& values) { return describeValues(values.data(),int(values.size())); }
std::string describeSorted(const Legacy& values) { auto sorted=combination(values); return describeLegacy(sorted); }
std::string describeCombo(const Combo& combo) { return describeValues(combo.ids.data(),combo.size); }

int duplicateCount(const GroupRule& group) { return group.duplicates; }
int duplicateCount(const Combo& combo) {
    int count=0;
    for (int i=1;i<combo.size;++i) if (combo.ids[i]==combo.ids[i-1]) ++count;
    return count;
}

template<class Rule>
std::vector<int> ruleOrder(const std::vector<Rule>& rules,int sort,int filter) {
    std::vector<int> order;
    order.reserve(rules.size());
    for (int i=0;i<int(rules.size());++i) {
        int n=duplicateCount(rules[i]);
        if (filter==0 || (filter==1 && n>0) || n==filter-2) order.push_back(i);
    }
    if (sort) std::ranges::sort(order,[&](int a,int b) {
        const auto& left=rules[a];
        const auto& right=rules[b];
        int x=duplicateCount(left),y=duplicateCount(right);
        if (x!=y && sort!=3) return sort==1?x>y:x<y;
        for (int i=0;i<4;++i) {
            int l=left.ids[i],r=right.ids[i];
            if (l==r) continue;
            if (l<0 || r<0 || nameOf(l)==nameOf(r)) return l<r;
            return nameOf(l)<nameOf(r);
        }
        return false;
    });
    return order;
}

std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> parts;
    size_t start=0;
    while (true) {
        auto pos=line.find('\t',start);
        if (pos==std::string::npos) { parts.push_back(line.substr(start)); break; }
        parts.push_back(line.substr(start,pos-start));
        start=pos+1;
    }
    return parts;
}
bool parseInteger(const std::string& text,int& value) {
    if (text.empty()) return false;
    int parsed=0;
    auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),parsed);
    if (ec!=std::errc{} || end!=text.data()+text.size() || parsed<0 || parsed>65535) return false;
    value=parsed;
    return true;
}
bool parseIdList(const std::string& text,std::vector<int>& ids) {
    ids.clear();
    if (text.empty()) return true;
    if (text.front()==',' || text.back()==',') return false;
    std::stringstream stream(text);
    std::string item;
    while (std::getline(stream,item,',')) {
        int id=0;
        if (!parseInteger(item,id)) return false;
        ids.push_back(id);
    }
    return true;
}
bool parseLegacyKey(const std::string& text,Legacy& out) {
    std::vector<int> ids;
    if (!parseIdList(text,ids) || ids.size()!=4) return false;
    out=combination(Legacy{ids[0],ids[1],ids[2],ids[3]});
    return true;
}
bool parseAmount(const std::string& text,double& out) {
    if (text.empty()) return false;
    char* end=nullptr;
    errno=0;
    double parsed=std::strtod(text.c_str(),&end);
    if (errno || end==text.c_str() || *end || !std::isfinite(parsed) || parsed<=0 || parsed>1e15) return false;
    out=parsed;
    return true;
}
bool validText(const std::string& text,size_t limit) {
    if (text.empty() || text.size()>limit) return false;
    for (unsigned char c:text) if (c<32 || c==127) return false;
    return true;
}
std::string formatAmount(double value) {
    char buffer[64];
    std::snprintf(buffer,sizeof(buffer),"%.6f",value);
    std::string text=buffer;
    while (!text.empty() && text.back()=='0') text.pop_back();
    if (!text.empty() && text.back()=='.') text.pop_back();
    return text.empty()?"0":text;
}
std::string priceText(const Sale& sale) { return formatAmount(sale.amount)+" "+sale.unit; }
std::string profitText(const Sale& sale) {
    std::string out=priceText(sale);
    if (sale.base>0 && sale.unit=="Divine Orb") out+=(sale.amount>=sale.base?" (+":" (")+formatAmount(sale.amount-sale.base)+" див)";
    return out;
}
std::string todayText() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char buffer[32];
    std::snprintf(buffer,sizeof(buffer),"%02u.%02u.%04u",now.wDay,now.wMonth,now.wYear);
    return buffer;
}
std::string currencyName(int index) {
    switch (index) {
        case 0: return "Divine Orb";
        case 1: return "Exalted Orb";
        case 2: return "Chaos Orb";
        case 3: return "Mirror of Kalandra";
        default: return "Divine Orb";
    }
}

bool parseCookiePair(const std::wstring& text,std::string& out) {
    std::wstring low(text);
    for (auto& c:low) c=wchar_t(towlower(c));
    auto extract=[&](std::wstring_view key)->std::string {
        auto pos=low.find(key);
        if (pos==std::wstring::npos) return {};
        pos+=key.size();
        std::string value;
        while (pos<text.size()) {
            auto c=text[pos];
            if (c==L';'||c==L' '||c==L'\t'||c==L'\r'||c==L'\n'||c==L'"'||c==L'\'') break;
            value+=char(c<128?c:'?');
            ++pos;
        }
        return value;
    };
    auto poe=extract(L"poessid="), cf=extract(L"cf_clearance=");
    if (poe.empty()||cf.empty()) return false;
    out="POESESSID="+poe+"; cf_clearance="+cf;
    return true;
}
bool readClipboardCookie(std::string& out) {
    if (!OpenClipboard(nullptr)) return false;
    bool ok=false;
    if (auto data=GetClipboardData(CF_UNICODETEXT)) {
        if (auto* text=static_cast<const wchar_t*>(GlobalLock(data))) {
            ok=parseCookiePair(text,out);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return ok;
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
    if (total==0 || black>total/2) return OmenState::Unknown;
    return red>=16?OmenState::Armed:OmenState::NotArmed;
}

bool dragMouse(HWND window,POINT from,POINT to) {
    if (!window || GetForegroundWindow()!=window) return false;
    auto abs=[&](POINT p){ return POINT{absoluteAxis(p.x,GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_CXVIRTUALSCREEN)),
                                          absoluteAxis(p.y,GetSystemMetrics(SM_YVIRTUALSCREEN),GetSystemMetrics(SM_CYVIRTUALSCREEN))}; };
    auto a=abs(from), b=abs(to);
    auto move=[&](POINT p){ auto e=mouseEvent(p.x,p.y,0); return SendInput(1,&e,sizeof(INPUT))==1; };
    if (!move(a)) return false;
    auto down=mouseEvent(a.x,a.y,MOUSEEVENTF_LEFTDOWN);
    if (SendInput(1,&down,sizeof(INPUT))!=1) return false;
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

class Roller final : public PluginSDK::Plugin {
    enum Phase { Idle, Countdown, Starting, Select, ChooseOrb, HoldShift, AimBelt, Apply, Wait } phase=Idle;
    Rules rules;
    int startKey=VK_F8;
    bool showPrices=false;
    std::ofstream dbg;
    std::string lastGates,lastDispatch,lastReply;
    uint64_t lastDbg=0;
    pricing::Market market;
    char proxyText[512]{};
    int proxyMode=0;
    std::string priceLabel(const Belt& belt,uint64_t now,bool exact) const {
        if (!belt.eligible || !belt.readable || rules.decide(belt.values,belt.effect)!=Keep) return "—";
        auto filter=pricing::filterFor(belt.values,belt.effect,exact);
        if (!filter) return "ERR";
        auto target=market.resolve(*filter,now);
        auto quote=market.find(target,now);
        if (!quote) return market.waiting(target,now);
        return quote->amount?formatAmount(*quote->amount):"xxx";
    }
    void drawPrices(uint64_t now) const {
        const auto& snap=funds[Bag].snap;
        const auto& grid=snap.Value.Grid;
        if (!snap.Ready || !grid.Valid || grid.CellSize<1) return;
        auto draw=ctx()->Game.IsMenuVisible()?ImGui::GetBackgroundDrawList():ImGui::GetForegroundDrawList();
        for (const auto& belt:belts) {
            if (!belt.eligible || !belt.readable || rules.decide(belt.values,belt.effect)!=Keep) continue;
            auto it=std::ranges::find(snap.Value.Items,belt.target.address,&Item::Address);
            if (it==snap.Value.Items.end()) continue;
            float x=it->ScreenValid?it->ScreenX:grid.GridScreenX+it->SlotX*grid.CellSize;
            float y=it->ScreenValid?it->ScreenY:grid.GridScreenY+it->SlotY*grid.CellSize;
            float w=it->ScreenValid?it->ScreenW:it->Width*grid.CellSize;
            if (!(w>12 && x>=0 && y>=0)) continue;
            for (bool exact:{false,true}) {
                auto text=priceLabel(belt,now,exact);
                auto size=ImGui::CalcTextSize(text.c_str());
                float scale=(std::min)(1.0f,(w/2-5)/(std::max)(1.0f,size.x));
                ImVec2 pos{exact?x+w-2-size.x*scale:x+2,y+2};
                draw->AddRectFilled({pos.x-2,pos.y-1},{pos.x+size.x*scale+2,pos.y+size.y*scale+1},IM_COL32(0,0,0,200),2);
                draw->AddText(ImGui::GetFont(),ImGui::GetFontSize()*scale,pos,exact?IM_COL32(80,255,110,255):IM_COL32(255,225,45,255),text.c_str());
            }
            const history::Sale* sold=history::bestFor(historySales,belt.values,belt.effect);
            if (sold && (sold->currency.empty()||history::lower(sold->currency)=="divine")) {
                auto group=groupOf(belt.values);
                auto text=formatAmount(sold->amount);
                if (group && group->duplicates>0 && sold->effect>=0) text+="-"+std::to_string(sold->effect)+"%";
                float h=it->ScreenValid?it->ScreenH:it->Height*grid.CellSize;
                auto size=ImGui::CalcTextSize(text.c_str());
                float scale=(std::min)(1.0f,(w/2-5)/(std::max)(1.0f,size.x));
                ImVec2 pos{x+w/2-size.x*scale/2,y+h-size.y*scale-3};
                draw->AddRectFilled({pos.x-2,pos.y-1},{pos.x+size.x*scale+2,pos.y+size.y*scale+1},IM_COL32(0,0,0,200),2);
                draw->AddText(ImGui::GetFont(),ImGui::GetFontSize()*scale,pos,IM_COL32(255,255,255,255),text.c_str());
            }
        }
    }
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
    std::vector<Legacy> marked;
    std::vector<Sale> sales;
    std::string sessionCookie, sessionStatus;
    std::string omenWarn;
    char sessionInput[4200]{};
    std::vector<history::Sale> historySales;
    std::set<std::string> historyKeys;
    std::map<std::string,double> historyPrices;
    std::future<history::Result> historyTask;
    uint64_t historyNext=0;
    std::string historyStatus;
    char historyLeagueText[256]{};
    salesync::Account account;
    std::future<salesync::Result> syncTask;
    uint64_t syncNext=0;
    std::string syncStatus;
    char fbKey[160]{},fbEmail[256]{},fbPassword[514]{};
    void syncTick(uint64_t now) {
        if (syncTask.valid()) {
            if (syncTask.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            auto result=syncTask.get();
            account=std::move(result.account);
            if (!result.error.empty()) {
                syncStatus=result.unauthorized?"Firebase: нет доступа. Проверьте Web API key и учётную запись":result.error;
                syncNext=now+(result.unauthorized?1800000:300000);
                dbgLog("firebase: "+result.error);
            } else {
                if (!account.uid.empty()) {
                    try { salesync::saveAccount(dataFolder,account); }
                    catch (...) { syncStatus="Не удалось сохранить firebase.dp"; }
                }
                for (auto& row:result.prices) historyPrices[row.first]=row.second;
                auto before=historySales.size();
                history::merge(historySales,historyKeys,result.remote);
                if (historySales.size()!=before) {
                    try { history::saveCache(dataFolder,historySales); }
                    catch (...) { syncStatus="Не удалось записать sales_cache.json"; }
                }
                syncStatus="Firebase: синхронизировано"+(result.patched?(", выгружено "+std::to_string(result.patched)):"")+
                    ", продаж всего "+std::to_string(historySales.size());
                syncNext=now+1200000;
                dbgLog("firebase: успех, новых +"+std::to_string(historySales.size()-before)+", выгружено "+std::to_string(result.patched));
            }
        }
        if (syncTask.valid() || now<syncNext || account.uid.empty()) return;
        try { syncTask=std::async(std::launch::async,salesync::sync,account,std::string(),std::string(),historySales,market.base?*market.base:0); }
        catch (...) { syncStatus="Не удалось запустить синхронизацию"; syncNext=now+60000; }
    }
    void dbgLog(const std::string& text) {
        if (dbg.is_open()) { dbg<<"history "<<text<<'\n'; dbg.flush(); }
    }
    double resolveBase(const history::Sale& sale) const {
        if (sale.base>0) return sale.base;
        if (historyPrices.empty() || sale.time.empty()) return 0;
        auto it=historyPrices.upper_bound(sale.time);
        if (it==historyPrices.begin()) return 0;
        return (--it)->second;
    }
    std::string historyLeague() const {
        if (!market.league.empty()) return market.league;
        std::string_view text=historyLeagueText;
        while (!text.empty() && (text.front()==' ' || text.front()=='\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back()==' ' || text.back()=='\t')) text.remove_suffix(1);
        return std::string(text);
    }
    void historyTick(uint64_t now) {
        if (historyTask.valid()) {
            if (historyTask.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            auto result=historyTask.get();
            if (result.unauthorized) {
                historyStatus="Cookie отклонён (401): сессия истекла. Введите заново с pathofexile2.com (POESESSID + cf_clearance)";
                historyNext=now+1800000;
                dbgLog("HTTP 401: сессия не принята");
            } else if (result.rate) {
                historyStatus="Лимит трейда. Повтор позже";
                historyNext=now+(result.retryAfter?result.retryAfter:900)*1000+60000;
                dbgLog("HTTP 429: пауза "+std::to_string(result.retryAfter)+" с");
            } else if (!result.error.empty()) {
                historyStatus=result.error;
                historyNext=now+300000;
                dbgLog("ошибка: "+result.error);
            } else {
                auto before=historySales.size();
                auto base=market.base?*market.base:0;
                for (auto& sale:result.sales) if (!sale.base) sale.base=base;
                history::merge(historySales,historyKeys,result.sales);
                historyStatus="Обновлено: "+std::to_string(historySales.size())+" продаж, новых +"+std::to_string(historySales.size()-before);
                historyNext=now+1200000;
                try { history::saveCache(dataFolder,historySales); }
                catch (...) { historyStatus="Не удалось записать sales_cache.json"; }
                dbgLog("успех: всего "+std::to_string(historySales.size())+", новых +"+std::to_string(historySales.size()-before));
                if (!account.uid.empty()) syncNext=0;
            }
        }
        if (historyTask.valid() || now<historyNext) return;
        if (sessionCookie.empty()) { historyStatus="Cookie-сессия не задана"; return; }
        auto league=historyLeague();
        if (league.empty()) { historyStatus="Лига истории не выбрана"; historyNext=now+60000; return; }
        try { historyTask=std::async(std::launch::async,history::fetch,sessionCookie,league); }
        catch (...) { historyStatus="Не удалось запустить загрузку истории"; historyNext=now+60000; }
    }
    bool saleOpen=false, saleError=false;
    Legacy saleCombo{};
    double salePrice=0;
    int saleUnit=0;
    std::string saleNotice;
    int groupSort=0,groupFilter=0;
    bool comboOpen=false;
    std::array<int,4> comboPick{};
    int comboThrough=50;
    bool threshold(int& value) {
        ImGui::SetNextItemWidth(100.0f);
        std::string label=value==50?"Все %":"До "+std::to_string(value)+"%";
        bool edited=false;
        if (ImGui::BeginCombo("##through",label.c_str())) {
            for (int n=50;n>=25;--n) {
                auto name=n==50?std::string("Все %"):"До "+std::to_string(n)+"%";
                if (ImGui::Selectable(name.c_str(),value==n)) {value=n;edited=true;}
                if (value==n) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        return edited;
    }
    std::string comboHint;
    std::string storageError;
    std::string loadError="Правила ещё не загружены";
    std::filesystem::path dataFolder;
    bool changedTab() const { return lockedTab>=0 && tab>=0 && lockedTab!=tab; }
    static std::filesystem::path dataDir() {
        wchar_t buf[MAX_PATH]{};
        auto length=GetEnvironmentVariableW(L"APPDATA",buf,MAX_PATH);
        if (!length || length>=MAX_PATH || !std::filesystem::path(buf).is_absolute()) return {};
        auto dir=std::filesystem::path(buf)/L"MagebloodReroller";
        std::error_code ec;
        std::filesystem::create_directories(dir,ec);
        return ec?std::filesystem::path{}:dir;
    }
    static bool migrateLegacy(const std::filesystem::path& oldDir,const std::filesystem::path& newDir) {
        for (const wchar_t* name:{L"journal.tsv",L"roller.ini",L"trade-budget.dat"}) {
            std::error_code ec;
            auto oldf=oldDir/name;
            auto newf=newDir/name;
            if (std::filesystem::exists(newf,ec)) continue;
            if (ec) return false;
            if (std::filesystem::exists(oldf,ec)) {
                if (!std::filesystem::copy_file(oldf,newf,std::filesystem::copy_options::none,ec)) return false;
            } else if (ec) return false;
        }
        return true;
    }
    void saveJournal() {
        if (!loadError.empty()) return;
        auto file=dataFolder/L"journal.tsv";
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(),ec);
        if (ec) { storageError="Не удалось сохранить правила и журнал"; return; }
        auto temp=file;
        temp+=L".tmp";
        std::ofstream out(temp,std::ios::binary|std::ios::trunc);
        if (!out) { storageError="Не удалось сохранить правила и журнал"; return; }
        auto writeIds=[&](const int* ids,int count) {
            out<<'\t';
            for (int i=0;i<count;++i) { if (i) out<<','; out<<ids[i]; }
        };
        out<<"MagebloodRoller journal 1\n";
        out<<"excluded";
        writeIds(rules.excluded.data(),int(rules.excluded.size()));
        out<<'\n';
        for (auto& group:rules.groups) {
            out<<"group"; writeIds(group.ids.data(),4-group.duplicates);
            if (group.through!=50) out<<'\t'<<group.through;
            out<<'\n';
        }
        for (auto& combo:rules.combinations) {
            out<<"combo"; writeIds(combo.ids.data(),combo.size);
            if (combo.through!=50) out<<'\t'<<combo.through;
            out<<'\n';
        }
        for (auto& key:marked) {
            out<<"mark"; writeIds(key.data(),4); out<<'\n';
        }
        out<<std::setprecision(17);
        for (auto& sale:sales) {
            out<<"sale\t"<<sale.date; writeIds(sale.combo.data(),4);
            out<<'\t'<<sale.amount<<'\t'<<sale.unit<<'\t'<<sale.base<<'\n';
        }
        out.close();
        if (!out || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(temp,ec);
            storageError="Не удалось сохранить изменения. Они действуют только до перезапуска";
            return;
        }
        storageError.clear();
    }
    bool loadJournal() {
        auto file=dataFolder/L"journal.tsv";
        std::error_code ec;
        if (!std::filesystem::exists(file,ec)) {
            if (ec) return false;
            rules=Rules{};
            marked.clear();
            sales.clear();
            return true;
        }
        std::ifstream in(file,std::ios::binary);
        std::string line;
        if (!std::getline(in,line)) return false;
        if (!line.empty() && line.back()=='\r') line.pop_back();
        if (line!="MagebloodRoller journal 1") return false;
        bool haveExcluded=false;
        Rules loaded;
        std::vector<Legacy> loadedMarks;
        std::vector<Sale> loadedSales;
        while (std::getline(in,line)) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            auto parts=splitTabs(line);
            if (parts.empty()) continue;
            int through=50;
            if ((parts[0]=="group" || parts[0]=="combo") && parts.size()==3 &&
                (!parseInteger(parts[2],through) || through<25 || through>50)) return false;
            if (parts[0]=="excluded") {
                std::vector<int> ids;
                if (haveExcluded || parts.size()!=2 || !parseIdList(parts[1],ids)) return false;
                haveExcluded=true;
                std::sort(ids.begin(),ids.end());
                ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
                loaded.excluded=std::move(ids);
            } else if (parts[0]=="group") {
                std::vector<int> ids;
                if ((parts.size()!=2 && parts.size()!=3) || !parseIdList(parts[1],ids) || ids.empty() || ids.size()>4) return false;
                std::sort(ids.begin(),ids.end());
                if (std::adjacent_find(ids.begin(),ids.end())!=ids.end()) return false;
                Legacy values{};
                values.fill(ids.front());
                std::copy(ids.begin(),ids.end(),values.begin());
                if (!loaded.excludeGroup(values,through)) return false;
            } else if (parts[0]=="combo") {
                std::vector<int> ids;
                if ((parts.size()!=2 && parts.size()!=3) || !parseIdList(parts[1],ids) || !loaded.addCombination(ids,through)) return false;
            } else if (parts[0]=="mark" && parts.size()==2) {
                Legacy key{};
                if (!parseLegacyKey(parts[1],key)) continue;
                if (std::find(loadedMarks.begin(),loadedMarks.end(),key)==loadedMarks.end()) loadedMarks.push_back(key);
            } else if (parts[0]=="sale" && (parts.size()==5 || parts.size()==6)) {
                Legacy key{};
                double amount=0,base=0;
                if (!validText(parts[1],32) || !parseLegacyKey(parts[2],key) || !parseAmount(parts[3],amount) ||
                    !validText(parts[4],64)) continue;
                if (parts.size()==6 && !parseAmount(parts[5],base)) continue;
                loadedSales.push_back({parts[1],key,amount,base,parts[4]});
            }
        }
        if (!haveExcluded || in.bad() || !in.eof()) return false;
        rules=std::move(loaded);
        marked=std::move(loadedMarks);
        sales=std::move(loadedSales);
        return true;
    }
    bool isMarked(const Legacy& key) const {
        return std::find(marked.begin(),marked.end(),key)!=marked.end();
    }
    void setMarked(const Legacy& key,bool on) {
        auto it=std::find(marked.begin(),marked.end(),key);
        if (on && it==marked.end()) marked.push_back(key);
        else if (!on && it!=marked.end()) marked.erase(it);
        saveJournal();
    }
    std::string salesLabel(const Legacy& values) const {
        auto key=combination(values);
        int count=0;
        const Sale* latest=nullptr;
        for (auto& sale:sales) {
            if (sale.combo!=key) continue;
            if (!latest) latest=&sale;
            ++count;
        }
        if (latest) return std::to_string(count)+" × · "+profitText(*latest);
        return isMarked(key)?"Продаётся":"+ Отметить";
    }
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
    int originalEffect=-1;
    std::vector<Target> queue;
    std::vector<Belt> belts;
    Wallet funds[2];
    std::string status;
    int available() const {
        return (mode==Stash?0:funds[Bag].total)+(mode==Bag?0:funds[Stash].total);
    }
    void scanBatch(Snapshot& bag,uint64_t now) {
        std::vector<Target> candidates;
        for (auto& belt:belts) {
            if (!belt.readable || (belt.eligible && rules.decide(belt.values,belt.effect)==roller::Unknown)) {
                reviewing=false;
                status="Жду данные всех поясов";
                return;
            }
            if (belt.eligible && rules.decide(belt.values,belt.effect)==Roll) candidates.push_back(belt.target);
        }
        if (!reviewing || preview!=candidates) {
            reviewing=true; preview=candidates; stamp=bag.ScanStamp;
            return;
        }
        for (auto& target:finished) {
            auto it=std::ranges::find(belts,target,&Belt::target);
            if (it==belts.end() || !it->eligible || rules.decide(it->values,it->effect)==Roll)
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
    void requestStart(bool fromButton) {
        if (!loadError.empty()) return stop(loadError);
        if (!ctx()->Game.IsInGame()) return stop("Войдите в игру");
        if (limit<0) return stop("Лимит не может быть отрицательным");
        omenWarn.clear();
        if (!omenGuard(ctx()->Game.GetGameWindow())) return stop("Omen of the Blessed в рюкзаке — освободите сток или уберите вручную");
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
            if (result==belts.end() || !result->eligible || rules.decide(result->values,result->effect)==roller::Unknown) return;
            if (result->target.address!=current.address && std::ranges::find(bag.Value.Items,current.address,&Item::Address)!=bag.Value.Items.end())
                return stop("Пояс переместился");
            bool updated=bag.Value.ServerRequestCounter!=counter || result->values!=original || result->effect!=originalEffect || result->target.address!=current.address;
            status=w.total==amount?"Жду расход Divine Orb":!updated?"Жду обновление Mageblood":"Сверяю результат";
            if (!receipt.accept(bag.ScanStamp,result->target.address,result->values,amount,w.total,updated,result->effect)) return;
            ++spent;
            current=result->target;
            phase=Select;
            if (rules.decide(result->values,result->effect)!=Roll) finishBelt(now);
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
        if (b==belts.end() || !b->eligible || rules.decide(b->values,b->effect)==roller::Unknown) return stop("Цель изменилась или недоступна");
        if (phase==Apply || phase==AimBelt || phase==HoldShift || phase==ChooseOrb) {
            auto& w=funds[selected];
            if (selected==Stash && changedTab()) return stop("Вкладка изменилась");
            if (!w.snap.Ready || w.snap.Value.Address!=storage || w.snap.AreaChangeCounter!=area) return stop("Источник недоступен");
            if (w.snap.ScanStamp==currencyStamp) return;
            if (w.total!=amount || b->values!=original || b->effect!=originalEffect || bag.Value.ServerRequestCounter!=counter) return stop("Изменение перед применением");
        }
        if (rules.decide(b->values,b->effect)!=Roll) { finishBelt(now); return; }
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
            storage=w.snap.Value.Address; amount=w.total; original=b->values; originalEffect=b->effect;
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
    const char* GetName() const override { return "Mageblood Reroller"; }
    void OnEnable(bool) override {
        startHeld=true;
        dataFolder=dataDir();
        const auto& dir=dataFolder;
        loadError="Недоступен каталог плагина или %APPDATA%\\MagebloodReroller";
        if (DirectoryPath().empty() || dir.empty()) return;
        loadError="Не удалось перенести данные из config в %APPDATA%\\MagebloodReroller";
        if (!migrateLegacy(DirectoryPath()/L"config",dir)) return;
        loadError="Не удалось прочитать правила из journal.tsv";
        if (!loadJournal()) return;
        loadError.clear();
        storageError.clear();
        status.clear();
        auto file=dir/L"roller.ini";
        int key=GetPrivateProfileIntW(L"Roller",L"StartKey",VK_F8,file.c_str());
        if (key>=VK_MBUTTON && key<=0xfe && key!=VK_F9 && !(key>=VK_LSHIFT && key<=VK_RMENU)) startKey=key;
        showPrices=GetPrivateProfileIntW(L"Roller",L"ShowPrices",0,file.c_str())==1;
        wchar_t league[256]{};
        GetPrivateProfileStringW(L"Roller",L"TradeLeague",L"",league,256,file.c_str());
        market.select(winrt::to_string(league));
        if (!market.task.valid()) market.store.load(dir/L"trade-budget.dat");
        proxyMode=GetPrivateProfileIntW(L"Roller",L"ProxyMode",0,file.c_str());
        wchar_t proxies[514]{};
        GetPrivateProfileStringW(L"Roller",L"TradeProxy",L"",proxies,514,file.c_str());
        auto text=winrt::to_string(proxies);
        strcpy_s(proxyText,text.size()<sizeof(proxyText)?text.c_str():"");
        market.configure(proxyMode,proxyText);
        if (proxyMode<0 || proxyMode>3) proxyMode=0;
        dbg.close();
        dbg.open(dir/L"debug.log",std::ios::trunc);
        dbgLog("enable: старт");
        try {
            try { sessionCookie=session::load(dir); } catch (...) { sessionCookie.clear(); }
            sessionStatus=sessionCookie.empty()?"Cookie-сессия не задана":"Cookie-сессия сохранена";
            wchar_t histLeague[256]{};
            GetPrivateProfileStringW(L"Roller",L"HistoryLeague",L"League",histLeague,256,file.c_str());
            strncpy_s(historyLeagueText,winrt::to_string(histLeague).c_str(),_TRUNCATE);
            dbgLog("enable: league");
            std::string cacheError;
            historySales=history::loadCache(dir,cacheError);
            for (auto& sale:historySales) historyKeys.insert(sale.key);
            if (!cacheError.empty()) historyStatus=cacheError;
            dbgLog("enable: кэш прочитан, продаж "+std::to_string(historySales.size()));
            try { account=salesync::loadAccount(dir); } catch (...) { account={}; }
            if (!account.uid.empty()) { syncStatus="Firebase: аккаунт подключён"; syncNext=0; }
        } catch (const std::exception& e) { historyStatus=std::string("Ошибка включения: ")+e.what(); }
          catch (...) { historyStatus="Ошибка включения"; }
        dbgLog("enable: готово");
    }
    void SaveSettings() override {
        if (!loadError.empty()) return;
        const auto& folder=dataFolder;
        std::error_code ec;
        std::filesystem::create_directories(folder,ec);
        auto file=folder/L"roller.ini";
        if (ec || !WritePrivateProfileStringW(L"Roller",L"StartKey",std::to_wstring(startKey).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"ProxyMode",std::to_wstring(market.mode).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"TradeProxy",winrt::to_hstring(market.addresses).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"TradeLeague",winrt::to_hstring(market.league).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"HistoryLeague",winrt::to_hstring(historyLeagueText).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"ShowPrices",showPrices?L"1":L"0",file.c_str()))
            status="Не удалось сохранить настройки. Они действуют до перезапуска";
    }
    void OnDisable() override {
        stop("Отключено");
        if (historyTask.valid()) historyTask.wait();
        if (syncTask.valid()) syncTask.wait();
        market.stop();
        market.finish(GetTickCount64());
        dbg.close();
    }
    void DrawUI() override {
        if (!loadError.empty()) return;
        auto now=GetTickCount64();
        if (phase==Idle) market.finish(now);
        if (phase==Idle && ownsShift && !releaseShift()) return;
        if (!ctx()->ImGuiContext) {
            if (phase!=Idle) stop("Окно Fixer недоступно");
            return;
        }
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        historyTick(now);
        syncTick(now);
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
        if (!ctx()->Game.IsInGame()) return;
        if (now>=next) {
            next=now+(phase==Idle?(showPrices?150:750):timing[speed].poll);
            refresh();
            if (dbg.is_open()) {
                auto gates="gates phase="+std::to_string(phase)+" showPrices="+std::to_string(showPrices)+
                    " leagues="+std::to_string(market.leagues.size())+
                    " bagReady="+std::to_string(funds[Bag].snap.Ready&&funds[Bag].snap.Value.Grid.Valid)+
                    " belts="+std::to_string(belts.size())+" | "+market.debugLine();
                if (gates!=lastGates || now-lastDbg>5000) { lastGates=gates; lastDbg=now; dbg<<gates<<'\n'; }
                if (market.dbgDispatch!=lastDispatch) { lastDispatch=market.dbgDispatch; dbg<<market.dbgDispatch<<'\n'; }
                if (market.dbgReply!=lastReply) { lastReply=market.dbgReply; dbg<<market.dbgReply<<'\n'; }
                dbg.flush();
            }
            if (phase!=Idle) advance(window,now);
            if (showPrices && (market.leagues.empty() || (funds[Bag].snap.Ready && funds[Bag].snap.Value.Grid.Valid)))
                market.update(belts,rules,now);
        }
        if (showPrices && active && phase==Idle && ctx()->Game.IsAttached()) drawPrices(now);
    }
    bool WantsOverlay() const override { return showPrices || phase!=Idle || GetTickCount64()<noticeUntil; }
    void DrawSettings() override {
        if (!ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        if (!loadError.empty()) {
            ImGui::TextWrapped("%s. Ролл и сохранение заблокированы. Исправьте ошибку и включите плагин заново.",loadError.c_str());
            return;
        }
        const bool idle=phase==Idle;
        const ImVec4 red(1.0f,0.62f,0.56f,1.0f), green(0.56f,0.85f,0.70f,1.0f);
        ImGui::Text("Divine Orb: рюкзак %d | вкладка %d | потрачено %d",funds[0].total,funds[1].total,spent);
        ImGui::BeginDisabled(!idle);
        ImGui::Combo("Источник",&mode,"Рюкзак\0Валютная вкладка\0Оба (сначала валютная вкладка)\0");
        if (mode!=Bag && !stashHint.empty()) ImGui::TextWrapped("%s",stashHint.c_str());
        ImGui::Combo("Скорость",&speed,"Медленно\0Нормально\0Быстро\0");
        ImGui::InputInt("Лимит (0 = без лимита)",&limit);
        if (limit<0) limit=0;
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
        if (phase==Idle) ImGui::TextDisabled("После старта закройте меню Fixer и оставьте рюкзак открытым.");
        if (phase==Countdown) ImGui::Text("До запуска: %d с",int((deadline-(std::min)(deadline,uint64_t(GetTickCount64()))+999)/1000));
        if (!status.empty()) ImGui::TextWrapped("%s%s",phase==Idle?"Последнее действие: ":"",status.c_str());

        if (ImGui::Checkbox("Показывать цену",&showPrices)) SaveSettings();
        if (showPrices) {
            ImGui::TextWrapped("Div: слева жёлтым — от эффекта минус 3 п. п. (без дублей — любой), справа зелёным — точный процент, если нет лотов — выше.");
            if (!market.leagues.empty() && ImGui::BeginCombo("Лига трейда",market.league.c_str())) {
                for (auto& league:market.leagues) if (ImGui::Selectable(league.c_str(),league==market.league)) {
                    market.select(league);
                    SaveSettings();
                }
                ImGui::EndCombo();
            }
            if (ImGui::TreeNode("Подключение к трейду")) {
                ImGui::Combo("Маршрут",&proxyMode,"Системный\0Только прокси\0Резерв при сбое\0По кругу (Round Robin)\0");
                if (proxyMode) {
                    ImGui::InputText("Прокси",proxyText,sizeof(proxyText));
                    ImGui::TextWrapped("Через запятую. SOCKS5: host:port, HTTP: http://host:port. Без паролей.");
                    if (proxyMode==2) ImGui::TextWrapped("Системный, затем прокси по очереди. Как только у маршрута заканчивается бюджет или возникает ошибка — переходим на следующий; освободившийся ранний маршрут снова приоритетен.");
                    if (proxyMode==3) ImGui::TextWrapped("Системный маршрут и прокси по очереди, переключение после каждого успеха. Выжженный маршрут пропускается.");
                }
                if (pricing::routes(proxyMode,proxyText)) {
                    if (ImGui::Button("Применить подключение")) {
                        market.configure(proxyMode,proxyText);
                        SaveSettings();
                    }
                } else ImGui::TextWrapped("Проверьте адрес и порт (1–65535)");
                auto tick=GetTickCount64();
                auto t=pricing::Budget::now();
                for (size_t i=0;i<market.pool.size();++i) {
                    const auto& h=market.health[i];
                    const auto& route=market.pool[i];
                    std::string info=h.checked?(h.success?"Доступен":"Ошибка"):"Не проверен";
                    if (h.retryAt>tick) info="Повтор через "+std::to_string((h.retryAt-tick+999)/1000)+" с";
                    else if (h.retryAt) info="Готов к повтору";
                    if (market.task.valid() && !market.changed && market.cursor==i) info="Запрос";
                    if (h.checked) info+=" · "+std::to_string(h.elapsed)+" мс";
                    if (const auto* b=market.store.find(route)) {
                        info+=" · "+std::to_string(b->used(t,300))+"/20 за 5 мин, "+std::to_string(b->used(t,21600))+"/450 за 6 ч";
                        auto end=b->until(t);
                        if (end>t) info+=" · пауза "+std::to_string((end-t)/60)+":"+std::to_string((end-t)%60);
                    }
                    ImGui::TextWrapped("%s%s: %s",i==market.cursor?"> ":"",route.empty()?"Системный":route.c_str(),info.c_str());
                }
                ImGui::TreePop();
            }
            if (market.base) ImGui::TextDisabled("База (мин нероковый Mageblood): %s div",formatAmount(*market.base).c_str());
            else ImGui::TextDisabled("База (мин нероковый Mageblood): ...");
            if (market.store.writeFailed) ImGui::TextWrapped("Не удалось записать бюджет на диск");
            if (market.pool.empty()) ImGui::TextWrapped("Поиск выключен: проверьте настройки подключения");
            else if (!market.error.empty()) ImGui::TextWrapped("%s. Повтор автоматически.",market.error.c_str());
            ImGui::TextWrapped("... — очередь, Loading — запрос, 429 — пауза (мин:сек), ERR — ошибка, xxx — нет цены в Divine.");
        }
        int toRoll=0, toKeep=0;
        for (auto& b:belts) {
            if (!b.readable || !b.eligible) continue;
            auto result=rules.decide(b.values,b.effect);
            if (result==Roll) ++toRoll;
            else if (result==Keep) ++toKeep;
        }
        ImGui::TextDisabled("Mageblood в рюкзаке: %d",int(belts.size()));
        ImGui::SameLine();
        ImGui::TextColored(red,"Роллить: %d",toRoll);
        ImGui::SameLine();
        ImGui::TextColored(green,"Оставить: %d",toKeep);

        if (ImGui::CollapsingHeader("Исключить из результата",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::BeginDisabled(!idle);
            ImGui::TextWrapped("Отмеченные Legacy — всегда. Для групп и сочетаний порог включительный: до 31% — роллить, с 32% — оставить.");
            for (int i=0;i<int(IM_ARRAYSIZE(knownLegacy));++i) {
                auto entry=knownLegacy[i];
                bool checked=rules.isExcluded(entry.id);
                std::string label(entry.name);
                if (i && i%3!=0) ImGui::SameLine();
                if (ImGui::Checkbox(label.c_str(),&checked)) {
                    rules.toggle(entry.id);
                    saveJournal();
                }
            }
            ImGui::Spacing();
            ImGui::SetNextItemWidth(235.0f);
            ImGui::Combo("Сортировка исключений",&groupSort,"По порядку добавления\0Больше дублей сначала\0Без дублей сначала\0По комбинации (A–Z)\0");
            ImGui::SetNextItemWidth(235.0f);
            ImGui::Combo("Показать группы",&groupFilter,"Все группы\0Только с дублями\0Без дублей\0Ровно 1 дубль\0Ровно 2 дубля\0Ровно 3 дубля\0");
            auto groups=ruleOrder(rules.groups,groupSort,groupFilter);
            ImGui::Text("Исключённые группы (%d из %d)",int(groups.size()),int(rules.groups.size()));
            if (groupFilter) ImGui::TextDisabled("Скрытые группы продолжают действовать");
            ImGui::PushID("groups");
            int removeGroup=-1;
            for (int i:groups) {
                auto& group=rules.groups[i];
                ImGui::PushID(i);
                if (ImGui::Button("Убрать")) removeGroup=i;
                ImGui::SameLine();
                if (threshold(group.through)) saveJournal();
                ImGui::SameLine();
                constexpr const char* counts[]={"без дублей","1 дубль","2 дубля","3 дубля"};
                ImGui::TextWrapped("%s · %s",describeValues(group.ids.data(),4-group.duplicates).c_str(),counts[group.duplicates]);
                ImGui::PopID();
            }
            ImGui::PopID();
            if (removeGroup>=0) {
                rules.groups.erase(rules.groups.begin()+removeGroup);
                saveJournal();
            }
            ImGui::TextUnformatted("Ручные сочетания с учётом повторов");
            ImGui::SameLine();
            ImGui::TextDisabled("(%d)",int(rules.combinations.size()));
            ImGui::SameLine();
            if (ImGui::Button("+ Исключить сочетание")) {
                comboPick={0,0,0,0}; comboThrough=50; comboHint.clear(); comboOpen=true;
            }
            if (comboOpen) {
                ImGui::PushID("comboEditor");
                for (int slot=0;slot<4;++slot) {
                    ImGui::PushID(slot);
                    ImGui::SetNextItemWidth(120.0f);
                    int pick=comboPick[slot];
                    std::string preview=pick?std::string(knownLegacy[pick-1].name):"Любой";
                    if (ImGui::BeginCombo("##pick",preview.c_str())) {
                        if (ImGui::Selectable("Любой",pick==0)) comboPick[slot]=0;
                        for (int j=0;j<int(IM_ARRAYSIZE(knownLegacy));++j) {
                            std::string name(knownLegacy[j].name);
                            if (ImGui::Selectable(name.c_str(),pick==j+1)) comboPick[slot]=j+1;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::PopID();
                    if (slot<3) ImGui::SameLine();
                }
                threshold(comboThrough);
                ImGui::SameLine();
                if (ImGui::Button("Исключить")) {
                    std::vector<int> ids;
                    for (int pick:comboPick) if (pick) ids.push_back(knownLegacy[pick-1].id);
                    if (ids.size()<2) comboHint="Выберите минимум два Legacy";
                    else if (!rules.addCombination(ids,comboThrough)) comboHint="Такое сочетание уже добавлено";
                    else { comboOpen=false; comboHint.clear(); saveJournal(); }
                }
                ImGui::SameLine();
                if (ImGui::Button("Отмена")) { comboOpen=false; comboHint.clear(); }
                if (!comboHint.empty()) { ImGui::SameLine(); ImGui::TextColored(red,"%s",comboHint.c_str()); }
                ImGui::PopID();
            }
            if (rules.combinations.empty()) ImGui::TextDisabled("Пока нет");
            int removeCombo=-1;
            ImGui::PushID("comboList");
            for (int i:ruleOrder(rules.combinations,groupSort,0)) {
                ImGui::PushID(i);
                if (ImGui::Button("Убрать")) removeCombo=i;
                ImGui::SameLine();
                if (threshold(rules.combinations[i].through)) saveJournal();
                ImGui::SameLine();
                ImGui::TextUnformatted(describeCombo(rules.combinations[i]).c_str());
                ImGui::PopID();
            }
            ImGui::PopID();
            if (removeCombo>=0) {
                rules.combinations.erase(rules.combinations.begin()+removeCombo);
                saveJournal();
            }
            ImGui::EndDisabled();
        }

        ImGui::Separator();
        std::string beltsHeader="Рюкзак · "+std::to_string(belts.size())+" Mageblood";
        if (ImGui::CollapsingHeader(beltsHeader.c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!omenWarn.empty()) ImGui::TextColored(red,"%s",omenWarn.c_str());
            ImGui::BeginDisabled(!idle);
            if (belts.empty()) ImGui::TextDisabled("Mageblood не найден в рюкзаке");
            else if (ImGui::BeginTable(showPrices?"pricedBelts":"beltsTable",showPrices?6:5,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Слот",ImGuiTableColumnFlags_WidthFixed,42.0f);
                ImGui::TableSetupColumn("Legacy",ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Решение",ImGuiTableColumnFlags_WidthFixed,82.0f);
                ImGui::TableSetupColumn("Продажи",ImGuiTableColumnFlags_WidthFixed,180.0f);
                ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,105.0f);
                if (showPrices) ImGui::TableSetupColumn("Div",ImGuiTableColumnFlags_WidthFixed,78.0f);
                ImGui::TableHeadersRow();
                for (int idx=0;idx<int(belts.size());++idx) {
                    auto& belt=belts[idx];
                    auto result=belt.readable && belt.eligible?rules.decide(belt.values,belt.effect):roller::Unknown;
                    ImGui::PushID(idx);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("#%02d",idx+1);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ряд %d, столбец %d",belt.target.y+1,belt.target.x+1);
                    ImGui::TableSetColumnIndex(1);
                    if (belt.eligible && result!=roller::Unknown) {
                        ImGui::PushStyleColor(ImGuiCol_Text,result==Roll?red:green);
                        ImGui::TextWrapped("%s",describeLegacy(belt.values).c_str());
                        if (belt.effect>=25) ImGui::Text("%d%%",belt.effect);
                        ImGui::PopStyleColor();
                    } else ImGui::TextDisabled("%s",!belt.readable?"Чтение":!belt.eligible?"Пропуск":"Нет данных");
                    ImGui::TableSetColumnIndex(2);
                    if (belt.eligible && result!=roller::Unknown) {
                        if (result==Roll) ImGui::TextColored(red,"Роллить");
                        else ImGui::TextColored(green,"Оставить");
                    } else ImGui::TextDisabled("—");
                    ImGui::TableSetColumnIndex(3);
                    if (belt.eligible && result!=roller::Unknown) {
                        auto label=salesLabel(belt.values);
                        if (ImGui::Button(label.c_str())) {
                            saleCombo=combination(belt.values);
                            salePrice=0; saleNotice.clear(); saleError=false; saleOpen=true;
                        }
                    } else ImGui::TextDisabled("—");
                    ImGui::TableSetColumnIndex(4);
                    if (belt.eligible && result!=roller::Unknown) {
                        auto group=groupOf(belt.values);
                        auto it=std::ranges::find_if(rules.groups,[&](auto& rule){return group && rule==*group;});
                        if (it!=rules.groups.end()) {
                            if (threshold(it->through)) saveJournal();
                        } else if (belt.effect>=25 && belt.effect<=50) {
                            if (ImGui::Button("Исключать") && rules.excludeGroup(belt.values,belt.effect)) saveJournal();
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Роллить эту группу до %d%% включительно. Порог можно изменить.",belt.effect);
                        } else ImGui::TextDisabled("Нет %%");
                    }
                    if (showPrices) {
                        ImGui::TableSetColumnIndex(5);
                        if (result!=Keep) ImGui::TextDisabled("—");
                        else for (bool exact:{false,true}) {
                            auto filter=pricing::filterFor(belt.values,belt.effect,exact);
                            ImGui::TextColored(exact?ImVec4(0.3f,1,0.43f,1):ImVec4(1,0.88f,0.18f,1),"%s",priceLabel(belt,GetTickCount64(),exact).c_str());
                            if (ImGui::IsItemHovered()) {
                                if (filter) *filter=market.resolve(*filter,GetTickCount64());
                                if (filter) ImGui::SetTooltip("%s\nДубли: %d | Эффект %s %d%% | Слоты чармов от %d\nМинимум в Divine Orb",
                                    describeValues(filter->group.ids.data(),4-filter->group.duplicates).c_str(),
                                    filter->group.duplicates,filter->exact?"ровно":"от",filter->effectMin,filter->charmMin);
                                else ImGui::SetTooltip("Недостаточно данных о Legacy или усилении");
                            }
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
        }

        if (saleOpen) {
            ImGui::Separator();
            ImGui::TextUnformatted("Продажи для комбинации:");
            ImGui::SameLine();
            ImGui::TextColored(green,"%s",describeSorted(saleCombo).c_str());
            ImGui::BeginDisabled(!idle);
            bool nowMarked=isMarked(saleCombo);
            if (ImGui::Checkbox("Продаётся",&nowMarked)) setMarked(saleCombo,nowMarked);
            ImGui::SameLine();
            ImGui::TextDisabled("Личная отметка, не считается сделкой");
            ImGui::SetNextItemWidth(130.0f);
            ImGui::InputDouble("Цена",&salePrice,0.0,0.0,"%.6f");
            ImGui::SameLine();
            constexpr const char* units="Divine Orb\0Exalted Orb\0Chaos Orb\0Mirror of Kalandra\0";
            ImGui::SetNextItemWidth(170.0f);
            ImGui::Combo("Валюта",&saleUnit,units);
            if (ImGui::Button("Записать продажу")) {
                if (!(std::isfinite(salePrice) && salePrice>0 && salePrice<=1e15)) {
                    saleNotice="Укажите цену больше нуля"; saleError=true;
                } else {
                    Sale sale{todayText(),saleCombo,salePrice,market.base?*market.base:0,currencyName(saleUnit)};
                    sales.insert(sales.begin(),sale);
                    // TODO: заглушка будущей функции продаж — пока подтверждаем добавление в память, а не запись на диск.
                    salePrice=0; saleNotice="Продажа записана: "+priceText(sale); saleError=false;
                    saveJournal();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Закрыть")) saleOpen=false;
            if (!saleNotice.empty()) ImGui::TextColored(saleError?red:green,"%s",saleNotice.c_str());
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("Журнал продаж")) {
            ImGui::TextDisabled("Только для справки. Отметки и цены не меняют очередь ролла.");
            ImGui::Text("Сделок: %d · отметок: %d",int(sales.size()),int(marked.size()));
            if (!storageError.empty()) ImGui::TextColored(red,"%s",storageError.c_str());
            ImGui::BeginDisabled(!idle);
            int removeSale=-1;
            ImGui::PushID("salesList");
            for (int i=0;i<int(sales.size());++i) {
                ImGui::PushID(i);
                auto& sale=sales[i];
                ImGui::BulletText("%s  %s — %s",sale.date.c_str(),describeSorted(sale.combo).c_str(),profitText(sale).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Удалить")) removeSale=i;
                ImGui::PopID();
            }
            ImGui::PopID();
            if (removeSale>=0) {
                sales.erase(sales.begin()+removeSale);
                saveJournal();
            }
            int removeMark=-1, openSaleMark=-1;
            ImGui::PushID("marksList");
            for (int i=0;i<int(marked.size());++i) {
                ImGui::PushID(i);
                ImGui::BulletText("%s — Продаётся",describeSorted(marked[i]).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Продан за…")) openSaleMark=i;
                ImGui::SameLine();
                if (ImGui::SmallButton("Снять отметку")) removeMark=i;
                ImGui::PopID();
            }
            ImGui::PopID();
            if (openSaleMark>=0) {
                saleCombo=marked[openSaleMark]; saleOpen=true;
                salePrice=0; saleNotice.clear(); saleError=false;
            }
            if (removeMark>=0) {
                marked.erase(marked.begin()+removeMark);
                saveJournal();
            }
            ImGui::EndDisabled();
        } else if (!storageError.empty()) ImGui::TextColored(red,"%s",storageError.c_str());

        if (ImGui::CollapsingHeader("История продаж")) {
            ImGui::TextWrapped("Учёт проданных Mageblood из истории trade-сайта pathofexile2.com. Кука нужна при первом запуске и когда истечёт: F12 → Application → Cookies → https://pathofexile2.com → скопируйте значения POESESSID и cf_clearance (можно скопировать всю строку Cookie как есть) и нажмите «Из буфера», либо вставьте вручную. Хранится зашифрованным (DPAPI) в %APPDATA%\\MagebloodReroller\\session.dp.");
            ImGui::SetNextItemWidth(320.0f);
            ImGui::InputText("Cookie сессии##session",sessionInput,sizeof(sessionInput),ImGuiInputTextFlags_Password);
            if (ImGui::Button("Открыть сайт##cookie"))
                ShellExecuteW(nullptr,L"open",L"https://pathofexile2.com/trade/history",nullptr,nullptr,SW_SHOWNORMAL);
            ImGui::SameLine();
            if (ImGui::Button("Из буфера##cookie")) {
                std::string parsed;
                if (readClipboardCookie(parsed)) {
                    memcpy(sessionInput,parsed.c_str(),parsed.size()+1);
                    sessionStatus="Куки взяты из буфера — нажмите «Сохранить сессию»";
                } else {
                    sessionStatus="В буфере нет пары POESESSID/cf_clearance — скопируйте их с pathofexile2.com";
                }
            }
            if (ImGui::Button("Сохранить сессию")) {
                if (!session::validCookie(sessionInput)) {
                    sessionStatus="Некорректная кука: 16–4096 печатных символов";
                } else {
                    try {
                        session::save(dataFolder,sessionInput);
                        sessionCookie=sessionInput;
                        sessionStatus="Cookie-сессия сохранена";
                    } catch (...) { sessionStatus="Не удалось сохранить сессию (DPAPI)"; }
                }
                SecureZeroMemory(sessionInput,sizeof(sessionInput));
            }
            if (!sessionCookie.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(green,"Сохранена");
                ImGui::SameLine();
                if (ImGui::Button("Отключить")) {
                    session::remove(dataFolder);
                    sessionCookie.clear();
                    sessionStatus="Cookie-сессия отключена";
                }
            }
            if (!sessionStatus.empty()) ImGui::TextDisabled("%s",sessionStatus.c_str());
            ImGui::Spacing();
            if (!market.league.empty()) ImGui::TextDisabled("Лига истории: %s (из настроек трейда)",market.league.c_str());
            else {
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::InputText("Лига истории##hist",historyLeagueText,sizeof(historyLeagueText))) SaveSettings();
            }
            ImGui::Text("Загружено продаж из истории: %d",int(historySales.size()));
            if (!historyStatus.empty()) ImGui::TextDisabled("%s",historyStatus.c_str());
            {
                auto sorted=historySales;
                std::ranges::sort(sorted,[](const auto& a,const auto& b){return a.time>b.time;});
                for (size_t i=0;i<(std::min)(sorted.size(),size_t(20));++i) {
                    const auto& sale=sorted[i];
                    auto when=sale.time.size()>=10?sale.time.substr(0,10):sale.time;
                    auto base=resolveBase(sale);
                    auto baseText=base>0?" · база "+formatAmount(base)+" div":"";
                    if (sale.hasLegacy)
                        ImGui::TextDisabled("%s  %s %s — %s, %d%%%s",when.c_str(),formatAmount(sale.amount).c_str(),
                            sale.currency.c_str(),describeSorted(sale.legacy).c_str(),sale.effect,baseText.c_str());
                    else
                        ImGui::TextDisabled("%s  %s %s — нет модов%s",when.c_str(),formatAmount(sale.amount).c_str(),sale.currency.c_str(),baseText.c_str());
                }
            }
            ImGui::Separator();
            ImGui::TextUnformatted("Синхронизация продаж между друзьями (Firebase)");
            if (account.uid.empty()) {
                ImGui::TextWrapped("Каждый участник получает учётную запись Firebase (email и пароль) и Web API key проекта magebloodselled. Данные хранятся зашифрованными (DPAPI) в %APPDATA%\\MagebloodReroller\\firebase.dp.");
                ImGui::SetNextItemWidth(320.0f);
                ImGui::InputText("Web API Key##fbkey",fbKey,sizeof(fbKey),ImGuiInputTextFlags_Password);
                ImGui::SetNextItemWidth(320.0f);
                ImGui::InputText("Email##fbemail",fbEmail,sizeof(fbEmail));
                ImGui::SetNextItemWidth(320.0f);
                ImGui::InputText("Пароль##fbpass",fbPassword,sizeof(fbPassword),ImGuiInputTextFlags_Password);
                if (ImGui::Button("Подключить") && !syncTask.valid()) {
                    auto key=std::string_view(fbKey);
                    auto email=std::string_view(fbEmail);
                    if (key.empty() || key.size()>=sizeof(fbKey) || email.empty() || email.size()>=sizeof(fbEmail) ||
                        email.find('@')==email.npos || fbPassword[0]=='\0') {
                        syncStatus="Заполните Web API key, email и пароль";
                    } else {
                        salesync::Account pending;
                        pending.key=fbKey;
                        syncTask=std::async(std::launch::async,salesync::sync,pending,std::string(fbEmail),std::string(fbPassword),historySales,market.base?*market.base:0);
                        syncStatus="Подключение к Firebase...";
                    }
                    SecureZeroMemory(fbPassword,sizeof(fbPassword));
                }
            } else {
                ImGui::TextColored(green,"Firebase подключён");
                ImGui::SameLine();
                ImGui::TextDisabled("(UID %s)",account.uid.c_str());
                if (ImGui::Button("Синхронизировать") && !syncTask.valid()) {
                    syncNext=0;
                }
                ImGui::SameLine();
                if (ImGui::Button("Отключить")) {
                    try { salesync::saveAccount(dataFolder,{}); } catch (...) {}
                    account={};
                    syncStatus="Firebase отключён";
                }
            }
            if (!syncStatus.empty()) ImGui::TextDisabled("%s",syncStatus.c_str());
        }

        if (ImGui::CollapsingHeader("Технические данные"))
            for (auto& b:belts) ImGui::TextWrapped("%s",b.raw.c_str());
    }
};
}
extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new Roller; }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("MagebloodRoller","Mageblood Reroller","0.6.6","Nik","Automated rerolls with budget controls.")
