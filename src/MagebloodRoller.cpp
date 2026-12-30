#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"
#include "core/Constants.h"
#include "core/Journal.h"
#include "core/JournalFiles.h"
#include "core/LegacyColors.h"
#include "core/Roll.h"
#include "core/SalesRules.h"
#include "core/SalesSummary.h"
#include "net/Trade.h"
#include "net/Session.h"
#include "net/TradeHistory.h"
#include "net/SalesSync.h"
#include "plugin_sdk/PluginUi.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <type_traits>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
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
        if (m.StatKey==appConfig.effectStatKey &&
            m.Value0>=kv::kEffectMin && m.Value0<=kv::kEffectMax && std::floor(m.Value0)==m.Value0) b.effect=int(m.Value0);
        for (int n=0;n<4;n++) if (m.StatKey==appConfig.legacyStatKeyPrefix+std::to_string(n+1)) {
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
    if (!i.Address || !(i.StackCount>0)) return false;
    if (i.Path==appConfig.divineItemPath) return true;
    for (const auto& name:appConfig.divineNames) if (i.BaseTypeName==name) return true;
    return false;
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
std::string describeRule(const roller::Rule& rule) { return describeValues(rule.ids.data(),rule.size); }



// Метка изменения правила: нулевая означает «неизвестно», порядок журнала её не двигает.
std::string relativeTime(unsigned stamp) {
    if (!stamp) return "—";
    const unsigned now=unsigned(std::time(nullptr));
    const unsigned ago=now>stamp?now-stamp:0;
    if (ago<60) return "только что";
    if (ago<3600) return std::to_string(ago/60)+" мин назад";
    if (ago<86400) return std::to_string(ago/3600)+" ч назад";
    if (ago<86400u*30) return std::to_string(ago/86400)+" дн назад";
    return std::to_string(ago/(86400u*30))+" мес назад";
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
    if (errno || end==text.c_str() || *end || !std::isfinite(parsed) || parsed<=0 || parsed>appConfig.maxAmount) return false;
    out=parsed;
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
// Сумма с явным знаком: форматAmount сам ставит минус, плюс добавляем только положительному.
std::string signedAmount(double value) { return value>=0 ? std::string("+")+formatAmount(value) : formatAmount(value); }
// Состав пояса крашеными именами с переносом по ширине: четыре полных имени в ячейку не помещаются
// и без переноса обрезались бы. Повторы id показываются повторами — они и есть дубли пояса.
void drawChips(const roller::Legacy& values,float width) {
    float used=0;
    bool first=true;
    for (int id:values) {
        if (id<0) break;
        const std::string name(roller::nameOf(id));
        if (name.empty()) continue;
        const float textWidth=ImGui::CalcTextSize(name.c_str()).x;
        if (!first && used+4.0f+textWidth>width) { ImGui::NewLine(); used=0; first=true; }
        if (!first) ImGui::SameLine(0.0f,4.0f);
        const unsigned rgb=roller::rgbOf(id);
        if (rgb) ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(float((rgb>>16)&0xFF)/255.0f,float((rgb>>8)&0xFF)/255.0f,float(rgb&0xFF)/255.0f,1.0f));
        ImGui::TextUnformatted(name.c_str());
        if (rgb) ImGui::PopStyleColor();
        used+=textWidth+4.0f;
        first=false;
    }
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

bool parseCookiePair(const std::wstring& text,std::string& poe,std::string& cf) {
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
    poe=extract(L"poesessid=");   // POESESSID в нижнем регистр
    cf=extract(L"cf_clearance=");
    return !poe.empty()||!cf.empty();
}
bool readClipboardCookie(std::string& poe,std::string& cf) {
    if (!OpenClipboard(nullptr)) return false;
    bool ok=false;
    if (auto data=GetClipboardData(CF_UNICODETEXT)) {
        if (auto* text=static_cast<const wchar_t*>(GlobalLock(data))) {
            ok=parseCookiePair(text,poe,cf);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return ok;
}

// Загрузка секции [Consts] roller.ini в appConfig. Отсутствующий, пустой или некорректный
// ключ оставляет дефолт kv. Вызывается из OnEnable до запуска фоновых задач; дальше appConfig
// только читается. Возвращает число применённых переопределений.
int loadConsts(const std::filesystem::path& file) {
    int applied=0;
    auto wide=[&](const wchar_t* key){
        wchar_t buf[4096]{};
        GetPrivateProfileStringW(L"Consts",key,L"",buf,4096,file.c_str());
        return std::wstring(buf);
    };
    auto trim=[](std::wstring s){
        while (!s.empty() && (s.front()==L' ' || s.front()==L'\t')) s.erase(s.begin());
        while (!s.empty() && (s.back()==L' ' || s.back()==L'\t')) s.pop_back();
        return s;
    };
    auto splitList=[&](const std::wstring& text){
        std::vector<std::wstring> parts;
        size_t start=0;
        while (true) {
            auto pos=text.find(L',',start);
            parts.push_back(text.substr(start,pos-start));
            if (pos==std::wstring::npos) break;
            start=pos+1;
        }
        return parts;
    };
    auto setWide=[&](const wchar_t* key,std::wstring& field){
        auto v=trim(wide(key));
        if (!v.empty()) { field=v; ++applied; }
    };
    auto setStr=[&](const wchar_t* key,std::string& field){
        auto v=trim(wide(key));
        if (!v.empty()) { field=winrt::to_string(v); ++applied; }
    };
    auto setList=[&](const wchar_t* key,std::vector<std::string>& field){
        std::vector<std::string> items;
        for (auto& part:splitList(wide(key))) {
            auto v=trim(part);
            if (!v.empty()) items.push_back(winrt::to_string(v));
        }
        if (!items.empty()) { field=items; ++applied; }
    };
    auto setInt=[&](const wchar_t* key,auto& field,long lo,long hi){
        auto v=trim(wide(key));
        if (v.empty()) return;
        wchar_t* end=nullptr;
        long n=wcstol(v.c_str(),&end,10);
        if (end==v.c_str() || *end || n<lo || n>hi) return;
        using F=std::decay_t<decltype(field)>;
        if constexpr (std::is_signed_v<F>) { field=F(n); ++applied; }
        else if (n>=0) { field=F(n); ++applied; }
    };
    auto setUInt=[&](const wchar_t* key,auto& field,uint64_t lo,uint64_t hi){
        auto v=trim(wide(key));
        if (v.empty()) return;
        wchar_t* end=nullptr;
        unsigned long long n=wcstoull(v.c_str(),&end,10);
        if (end!=v.c_str() && !*end && n>=lo && n<=hi) { field=std::decay_t<decltype(field)>(n); ++applied; }
    };
    auto setDouble=[&](const wchar_t* key,double& field){
        auto v=trim(wide(key));
        if (v.empty()) return;
        wchar_t* end=nullptr;
        double n=wcstod(v.c_str(),&end);
        if (end!=v.c_str() && !*end && std::isfinite(n) && n>0) { field=n; ++applied; }
    };
    auto setPair=[&](const wchar_t* key,std::pair<unsigned,unsigned>& field){
        auto v=trim(wide(key));
        if (v.empty()) return;
        unsigned a=0,b=0;
        if (swscanf_s(v.c_str(),L"%u:%u",&a,&b)==2 && a && b) { field={a,b}; ++applied; }
    };
    auto setTimeouts=[&](const wchar_t* key,std::array<int,4>& field){
        auto v=trim(wide(key));
        if (v.empty()) return;
        std::array<int,4> parsed{};
        int count=0;
        for (auto& part:splitList(v)) {
            if (count==4) return;
            auto t=trim(part);
            wchar_t* end=nullptr;
            long n=wcstol(t.c_str(),&end,10);
            if (end==t.c_str() || *end || n<1 || n>60000) return;
            parsed[count++]=int(n);
        }
        if (count==4) { field=parsed; ++applied; }
    };
    auto setWindows=[&](const wchar_t* key){
        auto v=trim(wide(key));
        if (v.empty()) return;
        std::array<std::pair<unsigned,unsigned>,4> parsed{};
        int count=0;
        for (auto& part:splitList(v)) {
            if (count==4) return;
            auto t=trim(part);
            unsigned a=0,b=0;
            if (swscanf_s(t.c_str(),L"%u:%u",&a,&b)!=2 || !a || !b) return;
            parsed[count++]=std::pair<unsigned,unsigned>{a,b};
        }
        if (count==4) { appConfig.budgetWindows=parsed; ++applied; }
    };
    auto setSpeed=[&](const wchar_t* key){
        auto v=trim(wide(key));
        if (v.empty()) return;
        int parsed[3][3]={};
        int count=0;
        for (auto& part:splitList(v)) {
            if (count==9) return;
            auto t=trim(part);
            wchar_t* end=nullptr;
            long n=wcstol(t.c_str(),&end,10);
            if (end==t.c_str() || *end || n<1 || n>1000) return;
            parsed[count/3][count%3]=int(n);
            ++count;
        }
        if (count==9) {
            for (int a=0;a<3;++a) for (int b=0;b<3;++b) appConfig.speedTimings[a][b]=parsed[a][b];
            ++applied;
        }
    };

    // Трейдовое API
    setWide(L"TradeHost",appConfig.tradeHost);
    setWide(L"TradeApiPrefix",appConfig.tradeApiPrefix);
    setStr(L"StatIdCharmSlots",appConfig.statIdCharmSlots);
    setStr(L"StatIdEffect",appConfig.statIdEffect);
    setStr(L"StatIdLegacyPrefix",appConfig.statIdLegacyPrefix);
    setStr(L"TradeRealm",appConfig.tradeRealm);
    setList(L"SkipLeagues",appConfig.skipLeagues);
    setStr(L"BaselineBody",appConfig.baselineBody);
    setInt(L"FetchLotLimit",appConfig.fetchLotLimit,1,100);
    setTimeouts(L"TradeTimeouts",appConfig.tradeTimeouts);
    setUInt(L"MaxTradeReply",appConfig.maxTradeReply,1048576,67108864);
    setUInt(L"RetryTradeStartMs",appConfig.retryTradeStartMs,1000,3600000);
    // Прокси-ветка через curl.exe
    setInt(L"CurlConnectTimeout",appConfig.curlConnectTimeout,1,120);
    setInt(L"CurlMaxTime",appConfig.curlMaxTime,1,300);
    setInt(L"CurlWaitMs",appConfig.curlWaitMs,100,60000);
    setUInt(L"Status429NoRetryMs",appConfig.status429NoRetryMs,1000,86400000);
    setUInt(L"Status429Ms",appConfig.status429Ms,1000,86400000);
    setUInt(L"StatusOtherMs",appConfig.statusOtherMs,1000,86400000);
    setPair(L"ReserveShort",appConfig.reserveShort);
    setPair(L"ReserveLong",appConfig.reserveLong);
    // История продаж
    setWide(L"HistoryHost",appConfig.historyHost);
    setWide(L"HistoryApiPrefix",appConfig.historyApiPrefix);
    setTimeouts(L"HistoryTimeouts",appConfig.historyTimeouts);
    setUInt(L"MaxHistoryReply",appConfig.maxHistoryReply,1048576,67108864);
    // Firebase
    setWide(L"FirebaseHost",appConfig.firebaseHost);
    setWide(L"FirebaseSalesPath",appConfig.firebaseSalesPath);
    setWide(L"FirebasePricesPath",appConfig.firebasePricesPath);
    setWide(L"FirebaseUsersPath",appConfig.firebaseUsersPath);
    setWide(L"FirebaseAuthHost",appConfig.firebaseAuthHost);
    setWide(L"FirebaseIdentityHost",appConfig.firebaseIdentityHost);
    setTimeouts(L"FirebaseTimeouts",appConfig.firebaseTimeouts);
    setUInt(L"MaxFirebaseReply",appConfig.maxFirebaseReply,1048576,67108864);
    setInt(L"TokenMarginSec",appConfig.tokenMarginSec,1,3600);
    setInt(L"TokenMinSec",appConfig.tokenMinSec,1,3600);
    setDouble(L"TokenFallbackSec",appConfig.tokenFallbackSec);
    // Интервалы ретраев и опроса
    setUInt(L"RetrySuccessMs",appConfig.retrySuccessMs,1000,604800000);
    setUInt(L"RetryErrorMs",appConfig.retryErrorMs,1000,604800000);
    setUInt(L"RetryUnauthorizedMs",appConfig.retryUnauthorizedMs,1000,604800000);
    setUInt(L"RetryStartFailedMs",appConfig.retryStartFailedMs,1000,604800000);
    setUInt(L"BaseRefreshMs",appConfig.baseRefreshMs,10000,604800000);
    setUInt(L"BaseFallbackMs",appConfig.baseFallbackMs,1000,604800000);
    setUInt(L"QuoteTtlMs",appConfig.quoteTtlMs,10000,604800000);
    setUInt(L"OfflinePauseMs",appConfig.offlinePauseMs,1000,3600000);
    setUInt(L"DefaultDelayMs",appConfig.defaultDelayMs,100,3600000);
    setUInt(L"PollPricesMs",appConfig.pollPricesMs,10,60000);
    setUInt(L"PollIdleMs",appConfig.pollIdleMs,10,60000);
    setUInt(L"PhaseDeadlineMs",appConfig.phaseDeadlineMs,1000,120000);
    setUInt(L"ActionDeadlineMs",appConfig.actionDeadlineMs,500,60000);
    setUInt(L"CountdownMs",appConfig.countdownMs,1000,60000);
    setUInt(L"StartGraceMs",appConfig.startGraceMs,1000,60000);
    setUInt(L"NoticeMs",appConfig.noticeMs,1000,60000);
    setSpeed(L"SpeedTimings");
    // Бюджет рейт-лимитов
    setWindows(L"BudgetWindows");
    // Лимиты размеров и sanity-границы
    setUInt(L"MaxCredFile",appConfig.maxCredFile,4096,67108864);
    setUInt(L"MaxCacheFile",appConfig.maxCacheFile,65536,268435456);
    setDouble(L"MaxPrice",appConfig.maxPrice);
    setDouble(L"MaxAmount",appConfig.maxAmount);
    setUInt(L"CookieMinLen",appConfig.cookieMinLen,1,kv::kCookieMaxLen);
    setUInt(L"CookieMaxLen",appConfig.cookieMaxLen,kv::kCookieMinLen,kv::kCookieMaxLen);
    if (appConfig.cookieMaxLen<appConfig.cookieMinLen) appConfig.cookieMaxLen=appConfig.cookieMinLen;
    // Детекция Omen
    setInt(L"OmenMinSize",appConfig.omenMinSize,2,64);
    setInt(L"OmenMaxSize",appConfig.omenMaxSize,64,4096);
    setInt(L"OmenRescanRed",appConfig.omenRescanRed,1,255);
    setInt(L"OmenRescanSleepMs",appConfig.omenRescanSleepMs,0,5000);
    setInt(L"OmenArmedRed",appConfig.omenArmedRed,1,64);
    // Имена предметов и маркеры модов
    setList(L"DivineNames",appConfig.divineNames);
    setStr(L"DivineItemPath",appConfig.divineItemPath);
    setList(L"MagebloodNames",appConfig.magebloodNames);
    setList(L"OmenNames",appConfig.omenNames);
    setStr(L"EffectStatKey",appConfig.effectStatKey);
    setStr(L"LegacyStatKeyPrefix",appConfig.legacyStatKeyPrefix);
    setStr(L"ModMarkerEffect",appConfig.modMarkerEffect);
    setStr(L"ModMarkerCharmSlot",appConfig.modMarkerCharmSlot);
    setStr(L"ModHasPrefix",appConfig.modHasPrefix);
    setStr(L"ModLegacyPrefix",appConfig.modLegacyPrefix);
    setStr(L"ThePrefix",appConfig.thePrefix);
    // UI
    setInt(L"SalesPageSize",appConfig.salesPageSize,1,1000);
    setInt(L"HistoryPageSize",appConfig.historyPageSize,1,1000);
    setStr(L"DefaultHistoryLeague",appConfig.defaultHistoryLeague);
    return applied;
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

OmenState omenArmed(HWND window,POINT pos,int w,int h,std::string& trace) {
    trace="rect="+std::to_string(pos.x)+","+std::to_string(pos.y)+" "+std::to_string(w)+"x"+std::to_string(h);
    if (!window) { trace+=" fail=no-window"; return OmenState::Unknown; }
    if (w<appConfig.omenMinSize || h<appConfig.omenMinSize || w>appConfig.omenMaxSize || h>appConfig.omenMaxSize) { trace+=" fail=size"; return OmenState::Unknown; }
    POINT origin{};
    if (!ClientToScreen(window,&origin)) { trace+=" fail=no-client-origin"; return OmenState::Unknown; }
    trace+=" origin="+std::to_string(origin.x)+","+std::to_string(origin.y);
    HDC screen=GetDC(nullptr);
    if (!screen) { trace+=" fail=no-dc"; return OmenState::Unknown; }
    HDC mem=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,w,h);
    HGDIOBJ old=SelectObject(mem,bmp);
    int red=0,black=0,total=0;
    int capX=origin.x+pos.x, capY=origin.y+pos.y;
    auto scan=[&](int& r,int& k,int& t)->int{
        r=k=t=0;
        if (!BitBlt(mem,0,0,w,h,screen,capX,capY,SRCCOPY)) return -1;
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=w;
        info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        std::vector<BYTE> bits(size_t(w)*h*4,0);
        if (!GetDIBits(mem,bmp,0,h,bits.data(),&info,DIB_RGB_COLORS)) return -2;
        for (int y=1;y<h-1;++y) for (int x=1;x<w-1;++x) {
            if (x>4 && x<w-5 && y>4 && y<h-5) continue;
            auto px=&bits[(size_t(y)*w+x)*4];
            int b=px[0],g=px[1],rr=px[2];
            ++t;
            if (rr==0 && g==0 && b==0) ++k;
            else if (rr>=150 && g<=80 && b<=80) ++r;
        }
        return t;
    };
    int rc=scan(red,black,total);
    if (rc==-1) {
        trace+=" fail=bitblt at "+std::to_string(capX)+","+std::to_string(capY);
    } else if (rc==-2) {
        trace+=" fail=dibits";
    } else {
        trace+=" red1="+std::to_string(red)+" black1="+std::to_string(black)+" total1="+std::to_string(total);
        if (red<appConfig.omenRescanRed) {
            Sleep(appConfig.omenRescanSleepMs);
            int r2=0,b2=0,t2=0;
            int rc2=scan(r2,b2,t2);
            if (rc2>0) {
                trace+=" red2="+std::to_string(r2)+" black2="+std::to_string(b2);
                if (r2>red) { red=r2; black=b2; total=t2; }
            }
        }
    }
    SelectObject(mem,old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr,screen);
    if (total==0 || black>total/2) return OmenState::Unknown;
    return red>=appConfig.omenArmedRed?OmenState::Armed:OmenState::NotArmed;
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
    bool tradeAuth=false;   // «Свой аккаунт»: запросы к трейду с кукой POESESSID из session.dp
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
            if (showPrices) for (bool exact:{false,true}) {
                auto text=priceLabel(belt,now,exact);
                auto size=ImGui::CalcTextSize(text.c_str());
                float scale=(std::min)(1.0f,(w/2-5)/(std::max)(1.0f,size.x));
                ImVec2 pos{exact?x+w-2-size.x*scale:x+2,y+2};
                draw->AddRectFilled({pos.x-2,pos.y-1},{pos.x+size.x*scale+2,pos.y+size.y*scale+1},IM_COL32(0,0,0,200),2);
                draw->AddText(ImGui::GetFont(),ImGui::GetFontSize()*scale,pos,exact?IM_COL32(80,255,110,255):IM_COL32(255,225,45,255),text.c_str());
            }
            const history::Sale* sold=history::bestFor(historySales,belt.values,belt.effect);
            if (sold && sales::isDivine(sold->currency)) {
                // оверлей показывает профит от базы и эффект; без известной базы профит не посчитать
                std::string text;
                ImU32 color=IM_COL32(255,255,255,255);
                if (const auto base=resolveBase(*sold); base>0) {
                    const double profit=sold->amount-base;
                    text=signedAmount(profit);
                    if (sold->effect>=0) text+="/"+std::to_string(sold->effect)+"%";
                    color=profit>0?IM_COL32(110,255,140,255):(profit<0?IM_COL32(255,110,110,255):IM_COL32(255,255,255,255));
                } else text="—";
                float h=it->ScreenValid?it->ScreenH:it->Height*grid.CellSize;
                auto size=ImGui::CalcTextSize(text.c_str());
                float scale=(std::min)(1.0f,(w/2-5)/(std::max)(1.0f,size.x));
                ImVec2 pos{x+w/2-size.x*scale/2,y+h-size.y*scale-3};
                draw->AddRectFilled({pos.x-2,pos.y-1},{pos.x+size.x*scale+2,pos.y+size.y*scale+1},IM_COL32(0,0,0,200),2);
                draw->AddText(ImGui::GetFont(),ImGui::GetFontSize()*scale,pos,color,text.c_str());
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
    // Профили скорости {hover,select,poll} в мс — в appConfig.speedTimings (дефолт kv::kSpeedTimings).
    bool ownsShift=false;
    int stashId=-1;
    std::string stashHint;

    std::string sessionEssid, sessionCf, sessionStatus;
    std::string omenWarn;
    // граница совпадает с session::validCookie: значение куки до kv::kCookieMaxLen печатных символов
    char essidInput[kv::kCookieMaxLen+1]{};
    char cfInput[kv::kCookieMaxLen+1]{};
    std::vector<history::Sale> historySales;
    std::set<std::string> historyKeys;
    std::map<std::string,double> historyPrices;
    std::map<std::string,std::string> historyNicks;   // uid → ник из Firebase
    std::map<std::string,int> histShown;              // сколько «показать ещё» нажато в ячейке пользователя
    std::future<history::Result> historyTask;
    uint64_t historyNext=0;
    std::string historyStatus;
    char historyLeagueText[256]{};
    salesync::Account account;
    std::future<salesync::Result> syncTask;
    uint64_t syncNext=0;
    std::string syncStatus;
    char fbKey[160]{},fbEmail[256]{},fbPassword[514]{};
    bool cacheDirty=false;
    std::string saveHistory() {
        cacheDirty=true;
        try { history::saveCache(dataFolder,historySales,historyNicks); }
        catch (const winrt::hresult_error& e) { return "sales_cache.json: "+winrt::to_string(e.message()); }
        catch (const std::exception& e) { return e.what(); }
        catch (...) { return "Не удалось записать sales_cache.json"; }
        cacheDirty=false;
        return {};
    }
    salesync::PriceQueue priceQueue;
    bool discardSync=false;
    void syncTick(uint64_t now) {
        if (market.freshBase && market.base) {
            market.freshBase=false;
            salesync::Sample sample{salesync::isoNow(),*market.base};
            if (!account.uid.empty()) priceQueue.offer(sample);
            else historyPrices[sample.time]=sample.value;
        }
        if (syncTask.valid()) {
            if (syncTask.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            auto result=syncTask.get();
            if (discardSync) { discardSync=false; return; }
            if (!result.authenticated) {
                syncStatus=result.unauthorized?"Firebase: нет доступа. Проверьте Web API key и учётную запись":result.error;
                syncNext=now+(result.unauthorized?appConfig.retryUnauthorizedMs:appConfig.retryErrorMs);
                dbgLog("firebase: "+result.error);
            } else {
                account=std::move(result.account);
                priceQueue.ack(result.acknowledged);
                try { salesync::saveAccount(dataFolder,account); }
                catch (...) { result.fail("Не удалось сохранить firebase.dp"); }
                for (auto& row:result.prices) historyPrices[row.first]=row.second;
                const auto nicksBefore=historyNicks;
                for (auto& row:result.nicks) historyNicks[row.first]=row.second;
                const bool nicksChanged=historyNicks!=nicksBefore;
                auto before=historySales.size();
                const int touched=history::merge(historySales,historyKeys,result.remote);
                // кэш пишем и когда изменилось только содержимое: merge дополняет уже известные
                // продажи владельцем и базой, не меняя число записей
                if (touched>0 || nicksChanged || cacheDirty) {
                    if (auto failure=saveHistory(); !failure.empty()) result.fail(failure);
                }
                syncStatus="Firebase: продаж "+std::to_string(historySales.size())+", новых "+std::to_string(historySales.size()-before)+
                    ", выгружено "+std::to_string(result.patched)+", ников "+std::to_string(historyNicks.size())+
                    ", цен "+std::to_string(historyPrices.size());
                auto latest=historyPrices.upper_bound(salesync::isoNow());
                if (latest!=historyPrices.begin()) syncStatus+=", база: "+formatAmount(std::prev(latest)->second)+" div";
                if (!result.error.empty()) syncStatus+="\n"+result.error;
                syncNext=now+(result.error.empty()?appConfig.retrySuccessMs:result.unauthorized?appConfig.retryUnauthorizedMs:appConfig.retryErrorMs);
                dbgLog(syncStatus);
            }
        }
        if (syncTask.valid() || (!priceQueue.ready && now<syncNext) || account.uid.empty()) return;
        try { syncTask=std::async(std::launch::async,salesync::sync,account,std::string(),std::string(),historySales,priceQueue.take()); }
        catch (...) { syncStatus="Не удалось запустить синхронизацию"; syncNext=now+appConfig.retryStartFailedMs; }
    }
    void dbgLog(const std::string& text) {
        if (dbg.is_open()) { dbg<<"history "<<text<<'\n'; dbg.flush(); }
    }
    double resolveBase(const history::Sale& sale) const {
        return sales::baseAt(sale,historyPrices);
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
                historyStatus="Cookie отклонён (401): сессия истекла. Введите заново с pathofexile2.com (POESESSID и cf_clearance отдельно)";
                historyNext=now+appConfig.retryUnauthorizedMs;
                dbgLog("HTTP 401: сессия не принята");
            } else if (result.rate) {
                historyStatus="Лимит трейда. Повтор позже";
                historyNext=now+(result.retryAfter?result.retryAfter:900)*1000+appConfig.retryStartFailedMs;
                dbgLog("HTTP 429: пауза "+std::to_string(result.retryAfter)+" с");
            } else if (!result.error.empty()) {
                historyStatus=result.error;
                historyNext=now+appConfig.retryErrorMs;
                dbgLog("ошибка: "+result.error);
            } else {
                auto before=historySales.size();
                for (auto& sale:result.sales) if (sale.owner.empty()) sale.owner=account.uid;
                history::merge(historySales,historyKeys,result.sales);
                for (size_t i=before;i<historySales.size();++i) historySales[i].base=resolveBase(historySales[i]);
                historyStatus="Обновлено: "+std::to_string(historySales.size())+" продаж, новых +"+std::to_string(historySales.size()-before);
                historyNext=now+appConfig.retrySuccessMs;
                if (auto failure=saveHistory(); !failure.empty()) historyStatus=failure;
                dbgLog(historyStatus);
                if (!account.uid.empty()) syncNext=0;
            }
        }
        if (historyTask.valid() || now<historyNext) return;
        if (sessionEssid.empty()) { historyStatus="Cookie-сессия не задана"; return; }
        auto league=historyLeague();
        if (league.empty()) { historyStatus="Лига истории не выбрана"; historyNext=now+appConfig.retryStartFailedMs; return; }
        try { historyTask=std::async(std::launch::async,history::fetch,sessionEssid,sessionCf,league); }
        catch (...) { historyStatus="Не удалось запустить загрузку истории"; historyNext=now+appConfig.retryStartFailedMs; }
    }

    int groupSort=0,groupFilter=0;
    bool comboPicked[16]={};
    int comboThrough=30;
    // Режим конструктора: 0 «Точный» (2–4 Legacy, остальные слоты любые, при четырёх — точный состав),
    // 1 «Дубль» (2–3 Legacy, дубли допустимы)
    int comboMode=0;
    // Состояние сворачиваемых секций вкладок; хранится в roller.ini
    bool sectionExcOpen=true,sectionNewOpen=true,sectionRulesOpen=true,sectionSalesOpen=true,sectionHistOpen=true;
    unsigned nowStamp() const { return unsigned(std::time(nullptr)); }
    bool threshold(int& value) {
        ImGui::SetNextItemWidth(100.0f);
        std::string label=value==kv::kEffectMax?"Все %":"До "+std::to_string(value)+"%";
        bool edited=false;
        if (ImGui::BeginCombo("##through",label.c_str())) {
            for (int n=kv::kEffectMax;n>=kv::kEffectMin;--n) {
                auto name=n==kv::kEffectMax?std::string("Все %"):"До "+std::to_string(n)+"%";
                if (ImGui::Selectable(name.c_str(),value==n) && value!=n) {value=n;edited=true;}
                if (value==n) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        return edited;
    }
    std::string comboHint;
    char ruleSearch[64]={};
    std::optional<roller::RuleKey> saleFilter;   // фильтр продаж по правилу-владельцу
    int saleTab=0;
    bool saleJump=false;
    int shownConflicts=kv::kSalesPageSize, shownKeeps=kv::kSalesPageSize;
    std::vector<roller::RuleKey> ruleSel;
    bool hideCoveredGroups=true;
    int bulkThrough=50;
    std::string storageError;
    std::string loadError="Правила ещё не загружены";
    bool journalMigrationPending=false;   // журнал в формате v1: нужна копия и перезапись в v3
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
    // Копия v1 делается до подмены журнала. Существующая копия годится только если она совпадает
    // с текущим журналом: чужая или обрезанная копия означала бы потерю единственного оригинала,
    // поэтому такой журнал не перезаписываем, а просим разобраться вручную.
    bool backupJournalV1() {
        auto file=dataFolder/L"journal.tsv";
        auto backup=file;
        backup+=L".v1.bak";
        std::error_code ec;
        if (std::filesystem::exists(backup,ec)) {
            if (ec) { storageError="Не удалось проверить резервную копию журнала"; return false; }
            const auto size=std::filesystem::file_size(backup,ec);
            if (!ec && size>0) {
                if (journal::sameFile(file,backup)) return true;   // копия уже есть и она эта же
                storageError="Резервная копия журнала journal.tsv.v1.bak не совпадает с текущим журналом. Rules не сохранены — сверьте обе вручную";
                return false;
            }
        }
        if (std::filesystem::copy_file(file,backup,std::filesystem::copy_options::overwrite_existing,ec)) return true;
        storageError="Не удалось сделать резервную копию журнала journal.tsv.v1.bak";
        return false;
    }
    void saveJournal() {
        if (!loadError.empty()) return;
        // без копии старый журнал не перезаписываем: правило остаётся в памяти, реролл работает
        if (journalMigrationPending && !backupJournalV1()) return;
        auto file=dataFolder/L"journal.tsv";
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(),ec);
        if (ec) { storageError="Не удалось сохранить правила и журнал"; return; }
        auto temp=file;
        temp+=L".tmp";
        {
            std::ofstream out(temp,std::ios::binary|std::ios::trunc);
            if (!out) { storageError="Не удалось сохранить правила и журнал"; return; }
            const std::string text=journal::serialize(rules);
            out.write(text.data(),std::streamsize(text.size()));
            out.close();
            if (!out) { storageError="Не удалось сохранить правила и журнал"; return; }
        }
        if (!MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(temp,ec);
            storageError="Не удалось сохранить изменения. Они действуют только до перезапуска";
            return;
        }
        journalMigrationPending=false;
        storageError.clear();
    }
    bool loadJournal(std::string& detail) {
        auto file=dataFolder/L"journal.tsv";
        std::error_code ec;
        if (!std::filesystem::exists(file,ec)) {
            if (ec) { detail="Не удалось проверить journal.tsv"; return false; }
            rules=Rules{};
            journalMigrationPending=false;   // журнала нет — мигрировать нечего
            return true;
        }
        // читаем ровно размер файла: частичное чтение раньше проходило как «конец файла»,
        // а потом неполные правила уходили на диск
        std::string text;
        if (!journal::readWholeFile(file,text,detail)) return false;
        std::string error;
        journal::LoadResult loaded;
        if (!journal::parse(text,loaded,error)) { detail=error.empty()?"Журнал повреждён":error; return false; }
        rules=std::move(loaded.rules);
        journalMigrationPending=loaded.legacy;
        return true;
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
        phase=Select; deadline=now+appConfig.phaseDeadlineMs;
    }
    void finishBelt(uint64_t now) {
        finished.push_back(queue.front());
        queue.erase(queue.begin());
        ++completed;
        if (queue.empty()) {
            phase=Starting; reviewing=false; deadline=now+appConfig.phaseDeadlineMs;
            status="Финальная проверка поясов";
        }
    }
    void stop(std::string why) {
        if (phase==HoldShift || phase==AimBelt || phase==Apply || phase==Wait) why+=". Проверьте курсор";
        if (!releaseShift()) why+=". Нажмите и отпустите левый Shift";
        noticeUntil=GetTickCount64()+appConfig.noticeMs; phase=Idle; status=why; queue.clear();
    }
    bool omenGuard(HWND window) {
        auto bag=ctx()->Inventory.ReadSnapshot(1);
        std::vector<const PluginSDK::InventoryItem*> omens;
        for (const auto& it:bag.Value.Items) {
            bool omen=false;
            for (const auto& name:appConfig.omenNames) if (it.BaseTypeName==name || it.UniqueName==name) { omen=true; break; }
            if (omen) omens.push_back(&it);
        }
        if (omens.empty()) return true;
        for (const auto* omen:omens) {
            POINT pos; int w=0,h=0;
            if (omen->ScreenValid && omen->ScreenW>0 && omen->ScreenH>0) {
                pos={LONG(omen->ScreenX),LONG(omen->ScreenY)};
                w=int(omen->ScreenW); h=int(omen->ScreenH);
            } else {
                auto& grid=bag.Value.Grid;
                if (!grid.Valid || grid.CellSize<1) { dbgLog("omen: нет ни rect, ни grid"); omenWarn="Omen: позиция не определена — сними рамку вручную"; continue; }
                pos={LONG(grid.GridScreenX+omen->SlotX*grid.CellSize),LONG(grid.GridScreenY+omen->SlotY*grid.CellSize)};
                w=int(omen->Width*grid.CellSize); h=int(omen->Height*grid.CellSize);
            }
            std::string trace;
            auto state=omenArmed(window,pos,w,h,trace);
            dbgLog("omen: state="+std::to_string(int(state))+" "+trace);
            if (state==OmenState::Armed) {
                omenWarn="Omen of the Blessed armed — сними красную рамку ПКМ и нажми снова";
                return false;
            }
            if (state==OmenState::Unknown) omenWarn="Omen of the Blessed: состояние не прочитано — сними рамку вручную на всякий случай";
        }
        return true;
    }
    void requestStart(bool fromButton) {
        if (!loadError.empty()) return stop(loadError);
        if (!ctx()->Game.IsInGame()) return stop("Войдите в игру");
        if (limit<0) return stop("Лимит не может быть отрицательным");
        omenWarn.clear();
        if (!omenGuard(ctx()->Game.GetGameWindow())) return stop("Omen of the Blessed armed — сними красную рамку ПКМ и нажми снова");
        phase=Countdown;
        deadline=GetTickCount64()+(fromButton?appConfig.countdownMs:0);
        status="Закройте меню и вернитесь в игру. F9 — отмена";
    }
    void start() {
        spent=completed=planned=0; finished.clear(); reviewing=false; backpack=0; next=0; lockedTab=stashId=-1; status="Ожидание свежего снимка";
        phase=Starting; deadline=GetTickCount64()+appConfig.startGraceMs; stamp=ctx()->Inventory.ReadSnapshot(1).ScanStamp;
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
            bool mageblood=false;
            for (const auto& name:appConfig.magebloodNames) if (i.UniqueName==name) { mageblood=true; break; }
            if (i.Address && mageblood)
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
                next=now+appConfig.speedTimings[speed][1];
            }
            stamp=bag.ScanStamp;
            deadline=now+appConfig.phaseDeadlineMs;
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
        const auto& t=appConfig.speedTimings[speed];   // 0:hover, 1:select, 2:poll
        next=sentAt+(phase==Wait?t[2]:phase==HoldShift || phase==AimBelt?t[1]:t[0]);
        deadline=sentAt+(phase==Wait?appConfig.phaseDeadlineMs:appConfig.actionDeadlineMs);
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
        std::string loadDetail;
        if (!loadJournal(loadDetail)) { if (!loadDetail.empty()) loadError=loadDetail; return; }
        loadError.clear();
        storageError.clear();
        // миграцию начинаем уже с чистыми ошибками, иначе сообщение о сбое записи затрётся
        if (journalMigrationPending) saveJournal();
        status.clear();
        auto file=dir/L"roller.ini";
        int key=GetPrivateProfileIntW(L"Roller",L"StartKey",VK_F8,file.c_str());
        if (key>=VK_MBUTTON && key<=0xfe && key!=VK_F9 && !(key>=VK_LSHIFT && key<=VK_RMENU)) startKey=key;
        showPrices=GetPrivateProfileIntW(L"Roller",L"ShowPrices",0,file.c_str())==1;
        // секции по умолчанию открыты; «Новое правило» свёрнуто, когда список правил уже непустой
        const auto flag=[&](const wchar_t* name,bool fallback){
            return GetPrivateProfileIntW(L"Roller",name,fallback?1:0,file.c_str())==1;
        };
        sectionExcOpen=flag(L"UiExcOpen",true);
        sectionNewOpen=flag(L"UiNewOpen",rules.rules.empty());
        sectionRulesOpen=flag(L"UiRulesOpen",true);
        sectionSalesOpen=flag(L"UiSalesOpen",true);
        sectionHistOpen=flag(L"UiHistOpen",true);
        wchar_t league[256]{};
        GetPrivateProfileStringW(L"Roller",L"TradeLeague",L"",league,256,file.c_str());
        market.select(winrt::to_string(league));
        if (!market.task.valid()) market.store.load(dir/L"trade-budget.dat");
        proxyMode=GetPrivateProfileIntW(L"Roller",L"ProxyMode",0,file.c_str());
        tradeAuth=GetPrivateProfileIntW(L"Roller",L"TradeAuth",0,file.c_str())==1;
        wchar_t proxies[514]{};
        GetPrivateProfileStringW(L"Roller",L"TradeProxy",L"",proxies,514,file.c_str());
        auto text=winrt::to_string(proxies);
        strcpy_s(proxyText,text.size()<sizeof(proxyText)?text.c_str():"");
        market.configure(proxyMode,proxyText);
        if (proxyMode<0 || proxyMode>3) proxyMode=0;
        dbg.close();
        dbg.open(dir/L"debug.log",std::ios::trunc);
        dbgLog("enable: старт");
        dbgLog("consts: применено переопределений "+std::to_string(loadConsts(file)));
        try {
            try { session::loadPair(dir,sessionEssid,sessionCf); } catch (...) { sessionEssid.clear(); sessionCf.clear(); }
            sessionStatus=sessionEssid.empty()?"Cookie-сессия не задана":"Cookie-сессия сохранена";
            market.essid=tradeAuth?sessionEssid:std::string();
            wchar_t histLeague[256]{};
            auto leagueDefault=winrt::to_hstring(appConfig.defaultHistoryLeague);
            GetPrivateProfileStringW(L"Roller",L"HistoryLeague",leagueDefault.c_str(),histLeague,256,file.c_str());
            strncpy_s(historyLeagueText,winrt::to_string(histLeague).c_str(),_TRUNCATE);
            dbgLog("enable: league");
            std::string cacheError;
            historySales=history::loadCache(dir,cacheError,&historyNicks);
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
            !WritePrivateProfileStringW(L"Roller",L"TradeAuth",tradeAuth?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"TradeProxy",winrt::to_hstring(market.addresses).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"TradeLeague",winrt::to_hstring(market.league).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"HistoryLeague",winrt::to_hstring(historyLeagueText).c_str(),file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"ShowPrices",showPrices?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"UiExcOpen",sectionExcOpen?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"UiNewOpen",sectionNewOpen?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"UiRulesOpen",sectionRulesOpen?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"UiSalesOpen",sectionSalesOpen?L"1":L"0",file.c_str()) ||
            !WritePrivateProfileStringW(L"Roller",L"UiHistOpen",sectionHistOpen?L"1":L"0",file.c_str()))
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
        market.finish(now);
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
            next=now+(phase==Idle?(showPrices?appConfig.pollPricesMs:appConfig.pollIdleMs):appConfig.speedTimings[speed][2]);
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
            const bool bagReady=funds[Bag].snap.Ready && funds[Bag].snap.Value.Grid.Valid;
            if (pricing::needsMarket(showPrices,!account.uid.empty(),market.leagues.empty() || bagReady))
                market.update(belts,rules,now,showPrices && bagReady);
        }
        if ((showPrices || !historySales.empty()) && active && phase==Idle && ctx()->Game.IsAttached()) drawPrices(now);
    }
    bool WantsOverlay() const override { return showPrices || !historySales.empty() || phase!=Idle || GetTickCount64()<noticeUntil; }
    void DrawSettings() override {
        if (!ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        if (!loadError.empty()) {
            ImGui::TextWrapped("%s. Ролл и сохранение заблокированы. Исправьте ошибку и включите плагин заново.",loadError.c_str());
            return;
        }
        const bool idle=phase==Idle;
        const ImVec4 red(1.0f,0.62f,0.56f,1.0f), green(0.56f,0.85f,0.70f,1.0f);
        // CollapsingHeader с указателем — это флаг видимости с крестиком, а не раскрытие:
        // секция исчезала бы навсегда. Раскрытие задаём SetNextItemOpen и сохраняем по изменению.
        auto section=[&](const char* label,bool& open){
            ImGui::SetNextItemOpen(open,ImGuiCond_Once);
            const bool shown=ImGui::CollapsingHeader(label);
            if (shown!=open) { open=shown; SaveSettings(); }
            return shown;
        };
        int toRoll=0, toKeep=0;
        for (auto& b:belts) {
            if (!b.readable || !b.eligible) continue;
            auto result=rules.decide(b.values,b.effect);
            if (result==Roll) ++toRoll;
            else if (result==Keep) ++toKeep;
        }
        ImGui::BeginDisabled(!idle);
        if (ImGui::Button("Старт через 5 секунд")) requestStart(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Стоп (F9)")) stop("Остановлено");
        if (!status.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s%s",phase==Idle?"Последнее действие: ":"",status.c_str());
        }
        {
            std::string fundsText="Divine Orb: рюкзак "+std::to_string(funds[0].total)+" | вкладка "+std::to_string(funds[1].total)+" | потрачено "+std::to_string(spent);
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-ImGui::CalcTextSize(fundsText.c_str()).x+ImGui::GetScrollX());
            ImGui::TextDisabled("%s",fundsText.c_str());
        }
        ImGui::Text("Mageblood в рюкзаке: %d",int(belts.size()));
        ImGui::SameLine();
        ImGui::TextColored(red,"Роллить: %d",toRoll);
        ImGui::SameLine();
        ImGui::TextColored(green,"Оставить: %d",toKeep);
        if (market.base) {
            std::string baseText="База (мин нероковый Mageblood): "+formatAmount(*market.base)+" div";
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-ImGui::CalcTextSize(baseText.c_str()).x+ImGui::GetScrollX());
            ImGui::TextDisabled("%s",baseText.c_str());
        }
        if ((showPrices || !account.uid.empty()) && !market.baseError.empty())
            ImGui::TextWrapped("База: %s. Повтор автоматически.",market.baseError.c_str());
        if (!storageError.empty()) ImGui::TextColored(red,"%s",storageError.c_str());

        if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem("Ролл")) {
            ImGui::Columns(2,"rollCols",false);
            ImGui::SetNextItemWidth(235.0f);
            ImGui::Combo("Источник",&mode,"Рюкзак\0Валютная вкладка\0Оба (сначала валютная вкладка)\0");
            if (mode!=Bag && !stashHint.empty()) ImGui::TextWrapped("%s",stashHint.c_str());
            ImGui::Combo("Скорость",&speed,"Медленно\0Нормально\0Быстро\0");
            ImGui::SetNextItemWidth(235.0f);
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
            if (phase==Idle) ImGui::TextDisabled("После старта закройте меню Fixer и оставьте рюкзак открытым.");
            ImGui::NextColumn();
            if (!omenWarn.empty()) ImGui::TextColored(red,"%s",omenWarn.c_str());
            if (phase==Countdown) ImGui::Text("До запуска: %d с",int((deadline-(std::min)(deadline,uint64_t(GetTickCount64()))+999)/1000));
            ImGui::TextWrapped("... — очередь, Loading — запрос, 429 — пауза (мин:сек), ERR — ошибка, xxx — нет цены в Divine.");
            ImGui::Columns(1);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Настройки")) {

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
                    if (ImGui::Checkbox("Свой аккаунт",&tradeAuth)) {
                        market.essid=tradeAuth?sessionEssid:std::string();
                        SaveSettings();
                    }
                    ImGui::TextWrapped(tradeAuth
                        ?(sessionEssid.empty()?"Куки сессии не заданы — запросы уйдут анонимно. Задайте POESESSID во вкладке «История» (та же кука, что обновляет историю продаж).":"Запросы к трейду идут с кукой аккаунта из «Истории» — GGG поднимает лимит сложности запросов.")
                        :"Анонимный аккаунт: запросы к трейду без куки — лимит сложности запросов ниже.");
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
                            const auto& w5=appConfig.budgetWindows[2];
                            const auto& w6=appConfig.budgetWindows[3];
                            info+=" · "+std::to_string(b->used(t,w5.first))+"/"+std::to_string(w5.second)+" за "+std::to_string(w5.first/60)+" мин, "+
                                std::to_string(b->used(t,w6.first))+"/"+std::to_string(w6.second)+" за "+std::to_string(w6.first/3600)+" ч";
                            auto end=b->until(t);
                            if (end>t) info+=" · пауза "+std::to_string((end-t)/60)+":"+std::to_string((end-t)%60);
                        }
                        ImGui::TextWrapped("%s%s: %s",i==market.cursor?"> ":"",route.empty()?"Системный":route.c_str(),info.c_str());
                    }
                    ImGui::TreePop();
                }
                if (market.store.writeFailed) ImGui::TextWrapped("Не удалось записать бюджет на диск");
                if (market.pool.empty()) ImGui::TextWrapped("Поиск выключен: проверьте настройки подключения");
                else if (!market.error.empty()) ImGui::TextWrapped("%s. Повтор автоматически.",market.error.c_str());
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Исключения")) {
            ImGui::BeginDisabled(!idle);
            // единый прогон вердиктов: счётчики правил и панель продаж используют один результат
            std::vector<const history::Sale*> salePtrs;
            salePtrs.reserve(historySales.size());
            for (const auto& sale:historySales) salePtrs.push_back(&sale);
            std::ranges::sort(salePtrs,[](const history::Sale* a,const history::Sale* b){ return a->time>b->time; });
            std::vector<sales::SaleVerdict> verdicts;
            std::vector<int> conflictPerRule;
            // индексы правил в вердиктах обязаны соответствовать текущему rules.rules:
            // любое изменение состава правил пересчитываем сразу, иначе ниже читаем чужие индексы
            auto recomputeVerdicts=[&](){
                conflictPerRule.assign(int(rules.rules.size()),0);
                sales::saleVerdicts(rules,salePtrs.data(),salePtrs.size(),verdicts,conflictPerRule);
            };
            auto typeLabel=[&](const roller::Rule& rule){
                if (!rule.exact) return std::string("состав");
                const int dup=4-rule.size;
                return std::string("группа · ")+(dup?std::to_string(dup)+" дубл.":"без дублей");
            };
            // поиск ищет по тому же тексту, что и показан в строке
            auto ruleSearchText=[&](const roller::Rule& rule){
                return typeLabel(rule)+(rule.noDup?" · без дублей":"")+" · "+describeRule(rule);
            };
            // выделение хранит ключи: после любого структурного изменения убираем ключи, которых больше нет
            auto pruneSelection=[&](){
                for (auto it=ruleSel.begin();it!=ruleSel.end();) {
                    bool found=false;
                    for (const auto& rule:rules.rules) if (roller::keyOf(rule)==*it) { found=true; break; }
                    if (found) ++it; else it=ruleSel.erase(it);
                }
            };
            recomputeVerdicts();
            auto legacyText=[&](int id){
                const unsigned rgb=roller::rgbOf(id);
                if (rgb) ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(float((rgb>>16)&0xFF)/255.0f,float((rgb>>8)&0xFF)/255.0f,float(rgb&0xFF)/255.0f,1.0f));
                return rgb!=0;
            };
            if (section("Всегда исключать",sectionExcOpen)) {
                ImGui::Indent(8.0f);
                for (int i=0;i<int(IM_ARRAYSIZE(knownLegacy));++i) {
                    auto entry=knownLegacy[i];
                    bool checked=rules.isExcluded(entry.id);
                    std::string label(entry.name);
                    if (i && i%7!=0) ImGui::SameLine();
                    const bool colored=legacyText(entry.id);
                    if (ImGui::Checkbox(label.c_str(),&checked)) {
                        rules.toggle(entry.id);
                        saveJournal();
                        recomputeVerdicts();
                    }
                    if (colored) ImGui::PopStyleColor();
                }
                ImGui::Unindent(8.0f);
            }
            auto queryTokens=[&](const char* text){
                std::vector<std::string> tokens; std::string token;
                std::istringstream ss(history::lower(text));
                while (ss>>token) tokens.push_back(token);
                return tokens;
            };
            auto matchesQuery=[&](const std::vector<std::string>& tokens,const std::string& name){
                if (tokens.empty()) return true;
                std::string lower=history::lower(name);
                for (const auto& t:tokens) if (lower.find(t)==std::string::npos) return false;
                return true;
            };
            if (section("Новое правило",sectionNewOpen)) {
                ImGui::Indent(8.0f);
                ImGui::PushID("ruleEditor");
                std::vector<int> pickedIds;
                for (int j=0;j<int(IM_ARRAYSIZE(knownLegacy));++j) if (comboPicked[knownLegacy[j].id]) pickedIds.push_back(knownLegacy[j].id);
                std::sort(pickedIds.begin(),pickedIds.end());
                ImGui::TextUnformatted("Новое правило, содержит:");
                for (int j=0;j<int(IM_ARRAYSIZE(knownLegacy));++j) {
                    int id=knownLegacy[j].id;
                    if (j && j%7!=0) ImGui::SameLine();
                    bool on=comboPicked[id];
                    bool disable=pickedIds.size()>=4 && !on;
                    if (disable) ImGui::BeginDisabled(true);
                    const bool colored=legacyText(id);
                    std::string label(knownLegacy[j].name);
                    ImGui::Checkbox(label.c_str(),&comboPicked[id]);
                    if (colored) ImGui::PopStyleColor();
                    if (disable) ImGui::EndDisabled();
                }
                // «Точный» требует 2–4 выбранных Legacy (остальные слоты «любые», при четырёх пояс точный),
                // «Дубль» — 2–3: четырёх разных флаконов с дублями не бывает, один — это исключение
                const int n=int(pickedIds.size());
                const bool exactAvail=n>=2, dupAvail=n>=2&&n<=3;
                int effective=comboMode;
                if (effective==0 && !exactAvail) effective=dupAvail?1:-1;
                else if (effective==1 && !dupAvail) effective=exactAvail?0:-1;
                const bool exact=effective==0 && n==4;
                const bool noDup=effective==0 && n<4;
                ImGui::TextUnformatted("Роллить до:");
                ImGui::SameLine();
                ImGui::PushID("ruleThrough");
                threshold(comboThrough);
                ImGui::PopID();
                ImGui::SameLine();
                ImGui::TextDisabled("тип:");
                ImGui::SameLine();
                auto modeButton=[&](int mode,const char* label,bool enabled){
                    const bool active=effective==mode;
                    if (active) ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(0.18f,0.44f,0.72f,1.0f));
                    if (!enabled) ImGui::BeginDisabled(true);
                    if (ImGui::SmallButton(label) && !active) { comboMode=mode; comboHint.clear(); }
                    if (!enabled) ImGui::EndDisabled();
                    if (active) ImGui::PopStyleColor();
                };
                modeButton(0,"Точный",exactAvail);
                ImGui::SameLine();
                modeButton(1,"Дубль",dupAvail);
                roller::Rule pickedCombo;
                pickedCombo.size=int(pickedIds.size());
                for (int i=0;i<pickedCombo.size;++i) pickedCombo.ids[i]=pickedIds[i];
                pickedCombo.exact=exact;
                pickedCombo.through=comboThrough;
                pickedCombo.noDup=noDup;
                ImGui::TextUnformatted("Получится:");
                ImGui::SameLine();
                if (n<2) ImGui::TextDisabled(n==1?"один Legacy — это исключение, отметь его в «Всегда исключать»":"выберите Legacy");
                else {
                    for (int id:pickedIds) {
                        ImGui::SameLine();
                        const bool colored=legacyText(id);
                        const std::string chip(nameOf(id));
                        ImGui::TextUnformatted(chip.c_str());
                        if (colored) ImGui::PopStyleColor();
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("· %s · до %d%%",
                        exact?"этот состав целиком":noDup?"пояс без дублей содержит состав, остальные слоты любые":"пояс содержит состав, дубли допустимы",comboThrough);
                    if (pickedCombo.valid()) {
                        ImGui::Text("покрывает %d групп",sales::coverageCount(rules,pickedCombo));
                        // какой пояс из рюкзака будет рероллиться этим правилом
                        ImGui::TextDisabled("Под правило рероллится:");
                        roller::Rules probe;
                        int shown=0;
                        for (const auto& belt:belts) {
                            if (!belt.eligible) continue;   // нечитаемый/испорченный пояс не рероллится
                            const auto group=roller::groupOf(belt.values);
                            if (!group || !probe.matchesSale(belt.values,*group,pickedCombo)) continue;
                            if (shown==8) { ImGui::TextDisabled("…"); break; }
                            drawChips(belt.values,ImGui::GetContentRegionAvail().x);
                            if (belt.effect>=0) { ImGui::SameLine(); ImGui::TextDisabled("· %d%%",belt.effect); }
                            ++shown;
                        }
                        if (!shown) ImGui::TextDisabled("нет подходящих поясов в рюкзаке");
                    }
                }
                if (effective<0) ImGui::BeginDisabled(true);
                if (ImGui::Button("Добавить правило")) {
                    if (n<2) comboHint=n==1?"Один Legacy — это исключение, отметь его в «Всегда исключать»":"Выберите Legacy";
                    else if (!rules.addRule(pickedIds,comboThrough,exact,noDup)) comboHint=exact?"Такой состав уже исключён":"Такое сочетание уже добавлено";
                    else { rules.rules.back().changed=nowStamp(); for (auto& b:comboPicked) b=false; comboMode=0; comboHint.clear(); saveJournal(); recomputeVerdicts(); }
                }
                if (effective<0) ImGui::EndDisabled();
                if (!comboHint.empty()) { ImGui::SameLine(); ImGui::TextColored(red,"%s",comboHint.c_str()); }
                ImGui::PopID();
                ImGui::Unindent(8.0f);
            }
            if (section("Правила",sectionRulesOpen)) {
                ImGui::Spacing();
                ImGui::SetNextItemWidth(235.0f);
                ImGui::InputText("Поиск##ruleSearch",ruleSearch,sizeof(ruleSearch));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(200.0f);
                ImGui::Combo("Показать",&groupFilter,"Все правила\0Только с дублями\0Без дублей\0Ровно 1 дубль\0Ровно 2 дубля\0Ровно 3 дубля\0");
                ImGui::SameLine();
                ImGui::Checkbox("Скрывать прикрытыми правилами",&hideCoveredGroups);
                ImGui::SetNextItemWidth(235.0f);
                ImGui::Combo("Сортировка",&groupSort,"По изменению — свежие сверху\0По конфликтам продаж\0");
                if (!ruleSel.empty()) {
                    ImGui::Text("Выбрано: %d",int(ruleSel.size()));
                    ImGui::SameLine();
                    ImGui::PushID("bulkThrough");
                    threshold(bulkThrough);
                    ImGui::PopID();
                    ImGui::SameLine();
                    if (ImGui::Button("Установить порог")) {
                        for (auto& rule:rules.rules)
                            for (const auto& sel:ruleSel)
                                if (roller::keyOf(rule)==sel) { rule.through=bulkThrough; rule.changed=nowStamp(); break; }
                        ruleSel.clear();
                        saveJournal();
                        recomputeVerdicts();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Убрать выбранные")) {
                        for (const auto& sel:ruleSel)
                            for (auto it=rules.rules.begin();it!=rules.rules.end();++it)
                                if (roller::keyOf(*it)==sel) { rules.rules.erase(it); break; }
                        ruleSel.clear();
                        saveJournal();
                        recomputeVerdicts();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Снять выделение")) ruleSel.clear();
                }
                std::vector<int> order;
                {
                    auto tokens=queryTokens(ruleSearch);
                    // сортировка идёт по полному списку правил: filter и поиск сужают уже готовый порядок
                    std::vector<int> sorted;
                    roller::orderRules(rules.rules,conflictPerRule,groupSort,sorted);
                    for (int i:sorted) {
                        const auto& rule=rules.rules[i];
                        if (!roller::matchesDupFilter(rule,groupFilter)) continue;
                        if (hideCoveredGroups && sales::ruleCovered(rules,rule)) continue;
                        if (!matchesQuery(tokens,ruleSearchText(rule))) continue;
                        order.push_back(i);
                    }
                }
                int uncoveredCount=0;
                for (const auto& rule:rules.rules) if (rule.exact && !sales::ruleCovered(rules,rule)) ++uncoveredCount;
                ImGui::Text("Правил: %d · показано %d · групп не покрыто правилами: %d",int(rules.rules.size()),int(order.size()),uncoveredCount);
                if (hideCoveredGroups) ImGui::TextDisabled("Скрытые правила продолжают действовать");
                std::vector<int> toRemove;
                bool dirty=false;
                ImGui::PushID("rulesTable");
                if (ImGui::BeginTable("rulesTable",7,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_ScrollY,ImVec2(0,420.0f))) {
                    ImGui::TableSetupScrollFreeze(0,1);
                    ImGui::TableSetupColumn("##sel",ImGuiTableColumnFlags_WidthFixed,26.0f);
                    ImGui::TableSetupColumn("Изменено",ImGuiTableColumnFlags_WidthFixed,92.0f);
                    ImGui::TableSetupColumn("Состав",ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Тип",ImGuiTableColumnFlags_WidthFixed,120.0f);
                    ImGui::TableSetupColumn("Порог",ImGuiTableColumnFlags_WidthFixed,110.0f);
                    ImGui::TableSetupColumn("Продажи",ImGuiTableColumnFlags_WidthFixed,160.0f);
                    ImGui::TableSetupColumn("##del",ImGuiTableColumnFlags_WidthFixed,30.0f);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    bool allSel=!order.empty();
                    for (int i:order) {
                        const auto key=roller::keyOf(rules.rules[i]);
                        bool found=false;
                        for (const auto& sel:ruleSel) if (sel==key) { found=true; break; }
                        if (!found) { allSel=false; break; }
                    }
                    if (ImGui::Checkbox("##selall",&allSel)) {
                        if (allSel) {
                            for (int i:order) {
                                const auto key=roller::keyOf(rules.rules[i]);
                                bool found=false;
                                for (const auto& sel:ruleSel) if (sel==key) { found=true; break; }
                                if (!found) ruleSel.push_back(key);
                            }
                        } else {
                            // снимаем только видимые: скрытые фильтром выделения сохраняют
                            for (int i:order) {
                                const auto key=roller::keyOf(rules.rules[i]);
                                for (auto it=ruleSel.begin();it!=ruleSel.end();)
                                    if (*it==key) it=ruleSel.erase(it); else ++it;
                            }
                        }
                    }
                    ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted("Изменено");
                    ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted("Состав");
                    ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted("Тип");
                    ImGui::TableSetColumnIndex(4); ImGui::TextUnformatted("Порог");
                    ImGui::TableSetColumnIndex(5); ImGui::TextUnformatted("Продажи");
                    ImGui::TableSetColumnIndex(6); ImGui::TextUnformatted("");
                    // строк может быть ~800: сабмитим только видимые (высота строк одинаковая, см. imgui_tables.cpp:159)
                    ImGuiListClipper clipper;
                    clipper.Begin(int(order.size()));
                    while (clipper.Step())
                    for (int n=clipper.DisplayStart;n<clipper.DisplayEnd;++n) {
                        int i=order[n];
                        auto& rule=rules.rules[i];
                        const auto key=roller::keyOf(rule);
                        ImGui::PushID(i);
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        bool sel=false;
                        for (const auto& s:ruleSel) if (s==key) { sel=true; break; }
                        if (ImGui::Checkbox("##rowsel",&sel)) {
                            if (sel) {
                                bool found=false;
                                for (const auto& s:ruleSel) if (s==key) { found=true; break; }
                                if (!found) ruleSel.push_back(key);
                            } else {
                                for (auto it=ruleSel.begin();it!=ruleSel.end();++it)
                                    if (*it==key) { ruleSel.erase(it); break; }
                            }
                        }
                        const std::string changedText=relativeTime(rule.changed);
                        ImGui::TableSetColumnIndex(1);
                        if (rule.changed) ImGui::TextUnformatted(changedText.c_str());
                        else ImGui::TextDisabled("—");
                        ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(describeRule(rule).c_str());
                        ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(typeLabel(rule).c_str());
                        if (rule.noDup) { ImGui::SameLine(); ImGui::TextColored(red,"без дублей"); }
                        ImGui::TableSetColumnIndex(4);
                        if (threshold(rule.through)) { rule.changed=nowStamp(); dirty=true; }
                        ImGui::TableSetColumnIndex(5);
                        if (conflictPerRule[i]>0) {
                            std::string label="зароллит продажи: "+std::to_string(conflictPerRule[i])+"##sales";
                            ImGui::PushStyleColor(ImGuiCol_Text,red);
                            if (ImGui::SmallButton(label.c_str())) { saleFilter=roller::keyOf(rule); saleTab=0; saleJump=true; sectionSalesOpen=true; }
                            ImGui::PopStyleColor();
                        } else {
                            ImGui::TextDisabled("продаж не задевает");
                        }
                        ImGui::TableSetColumnIndex(6);
                        if (ImGui::SmallButton("X##del")) toRemove.push_back(i);
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::PopID();
                // порог меняли в таблице: вердикты продаж должны соответствовать новым порогам в этом же кадре
                if (dirty) { saveJournal(); recomputeVerdicts(); }
                if (!toRemove.empty()) {
                    for (int i:toRemove) {
                        const auto key=roller::keyOf(rules.rules[i]);
                        for (auto it=ruleSel.begin();it!=ruleSel.end();)
                            if (*it==key) it=ruleSel.erase(it); else ++it;
                    }
                    std::sort(toRemove.begin(),toRemove.end());
                    for (auto it=toRemove.rbegin();it!=toRemove.rend();++it) rules.rules.erase(rules.rules.begin()+*it);
                    saveJournal();
                    recomputeVerdicts();
                }
                if (saleJump) { saleJump=false; ImGui::SetScrollHereY(0.0f); }
            }
            const bool salesOpen=section("Продажи",sectionSalesOpen);
            if (salesOpen) {
                ImGui::Indent(8.0f);
                int filterRule=-1;
                if (saleFilter) {
                    for (int i=0;i<int(rules.rules.size());++i)
                        if (roller::keyOf(rules.rules[i])==*saleFilter) { filterRule=i; break; }
                    if (filterRule<0) saleFilter.reset();   // правило удалено — фильтр снят
                }
                std::vector<int> conflictIdx,keepIdx;
                for (size_t i=0;i<verdicts.size();++i) {
                    if (!verdicts[i].valid) continue;
                    if (filterRule>=0) {
                        // фильтр по правилу оставляет только те конфликты, владельцем которых оно является
                        if (verdicts[i].state==sales::SaleState::Conflict) {
                            const int owner=verdicts[i].groupRule>=0?verdicts[i].groupRule:verdicts[i].rule;
                            if (owner==filterRule) conflictIdx.push_back(int(i));
                        }
                        continue;
                    }
                    if (verdicts[i].state==sales::SaleState::Conflict) conflictIdx.push_back(int(i));
                    else keepIdx.push_back(int(i));
                }
                std::ranges::sort(conflictIdx,[&](int a,int b){ return salePtrs[a]->effect<salePtrs[b]->effect; });
                std::ranges::sort(keepIdx,[&](int a,int b){ return salePtrs[a]->time>salePtrs[b]->time; });
                ImGui::PushID("saleTabs");
                // Selectable с шириной 0 растягивает хитбокс на всю строку и SameLine() после него не поддерживается
                const float tabWidth=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*0.5f;
                ImGui::PushStyleColor(ImGuiCol_Text,red);
                if (ImGui::Selectable(("Зароллит: "+std::to_string(int(conflictIdx.size()))+"##salec").c_str(),saleTab==0,0,ImVec2(tabWidth,0.0f))) saleTab=0;
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text,green);
                if (ImGui::Selectable(("Оставит: "+std::to_string(int(keepIdx.size()))+"##salek").c_str(),saleTab==1,0,ImVec2(tabWidth,0.0f))) saleTab=1;
                ImGui::PopStyleColor();
                ImGui::PopID();
                if (saleFilter && filterRule>=0) {
                    const std::string filterLabel=ruleSearchText(rules.rules[filterRule]);
                    ImGui::TextColored(red,"фильтр по правилу: %s",filterLabel.c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Сбросить##salefilter")) saleFilter.reset();
                }
                const std::vector<int>& idx=(saleTab==0)?conflictIdx:keepIdx;
                int shown=(saleTab==0)?shownConflicts:shownKeeps;
                ImGui::BeginChild("saleList",ImVec2(0,240.0f),ImGuiChildFlags_Borders);
                int showN=(std::min)(shown,int(idx.size()));
                for (int n=0;n<showN;++n) {
                    int i=idx[n];
                    const auto* sale=salePtrs[i];
                    const auto& v=verdicts[i];
                    ImGui::PushID(i);
                    auto when=sale->time.size()>=10?sale->time.substr(0,10):sale->time;
                    auto grp=roller::groupOf(sale->legacy);
                    std::string comp=grp?describeValues(grp->ids.data(),4-grp->duplicates):describeSorted(sale->legacy);
                    std::string dupText=(grp&&grp->duplicates>0)?" · "+std::to_string(grp->duplicates)+" дуб.":"";
                    ImGui::TextDisabled("%s · %s %s — %s%s · эффект %d%% · %d чар. · %s",when.c_str(),formatAmount(sale->amount).c_str(),sale->currency.c_str(),comp.c_str(),dupText.c_str(),sale->effect,sale->charms,sale->league.c_str());
                    if (v.state==sales::SaleState::Conflict) {
                        ImGui::PushStyleColor(ImGuiCol_Text,red);
                        const int ruleIdx=(v.rule>=0&&v.rule<int(rules.rules.size()))?v.rule:-1;
                        const int groupIdx=(v.groupRule>=0&&v.groupRule<int(rules.rules.size()))?v.groupRule:-1;
                        if (ruleIdx>=0) ImGui::TextUnformatted(("Зароллит: «"+describeRule(rules.rules[ruleIdx])+(rules.rules[ruleIdx].noDup?", без дублей":"")+"» до "+std::to_string(v.through)+"% — пояс продан на "+std::to_string(sale->effect)+"%").c_str());
                        else if (groupIdx>=0) ImGui::TextUnformatted(("Зароллит: группа «"+comp+"» с порогом "+std::to_string(v.groupThrough)+"% — пояс продан на "+std::to_string(sale->effect)+"%").c_str());
                        else ImGui::TextUnformatted("Зароллит: в составе есть всегда исключаемый Legacy");
                        ImGui::PopStyleColor();
                        if (ruleIdx>=0) {
                            if (sale->effect>kv::kEffectMin) {
                                if (ImGui::SmallButton(("Роллить только до "+std::to_string(sale->effect-1)+"%##fix").c_str())) {
                                    if (sales::lowerRulesForSale(rules,*sale)) { saveJournal(); recomputeVerdicts(); }
                                }
                            } else {
                                ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(0.6f,0.13f,0.13f,1.0f));
                                if (ImGui::SmallButton("Удалить правила состава##fix")) {
                                    if (sales::dropRulesForSale(rules,*sale)) { pruneSelection(); saveJournal(); recomputeVerdicts(); }
                                }
                                ImGui::PopStyleColor();
                            }
                        }
                    } else if (v.state==sales::SaleState::Protected) {
                        ImGui::PushStyleColor(ImGuiCol_Text,green);
                        ImGui::TextUnformatted(("Оставит: порог "+std::to_string(v.through)+"% — этот пояс был на "+std::to_string(sale->effect)+"%").c_str());
                        ImGui::PopStyleColor();
                    } else {
                        ImGui::TextDisabled("Оставит: правил для такого состава нет");
                    }
                    ImGui::PopID();
                }
                if (showN<int(idx.size())) {
                    if (ImGui::SmallButton(("Показать ещё (осталось "+std::to_string(int(idx.size())-showN)+")##more").c_str())) {
                        if (saleTab==0) shownConflicts+=appConfig.salesPageSize; else shownKeeps+=appConfig.salesPageSize;
                    }
                }
                if (idx.empty()) {
                    bool anyValid=false; for (const auto& vv:verdicts) if (vv.valid) { anyValid=true; break; }
                    if (historySales.empty()) ImGui::TextUnformatted("Продаж ещё нет — загрузите историю во вкладке «История»");
                    else if (!anyValid) ImGui::TextUnformatted("Ни одной продажи с полным составом Legacy (25-50%)");
                    else if (filterRule>=0) { ImGui::TextDisabled("Фильтр ничего не дал"); if (ImGui::SmallButton("Сбросить##emptyfilter")) saleFilter.reset(); }
                    else if (saleTab==0) ImGui::TextDisabled("Конфликтов нет");
                    else ImGui::TextDisabled("Защищённых продаж нет");
                }
                ImGui::EndChild();
                ImGui::Unindent(8.0f);
            }
            // EndDisabled вне условия: при свёрнутой секции «Продажи» стек ImGui иначе не закрывается
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Рюкзак")) {
            ImGui::BeginDisabled(!idle);
            if (belts.empty()) ImGui::TextDisabled("Mageblood не найден в рюкзаке");
            else if (ImGui::BeginTable(showPrices?"pricedBelts":"beltsTable",showPrices?5:4,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Слот",ImGuiTableColumnFlags_WidthFixed,42.0f);
                ImGui::TableSetupColumn("Legacy",ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Решение",ImGuiTableColumnFlags_WidthFixed,82.0f);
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
                        if (belt.effect>=kv::kEffectMin) ImGui::Text("%d%%",belt.effect);
                        ImGui::PopStyleColor();
                    } else ImGui::TextDisabled("%s",!belt.readable?"Чтение":!belt.eligible?"Пропуск":"Нет данных");
                    ImGui::TableSetColumnIndex(2);
                    if (belt.eligible && result!=roller::Unknown) {
                        if (result==Roll) ImGui::TextColored(red,"Роллить");
                        else ImGui::TextColored(green,"Оставить");
                    } else ImGui::TextDisabled("—");
                    ImGui::TableSetColumnIndex(3);
                    if (belt.eligible && result!=roller::Unknown) {
                        auto group=groupOf(belt.values);
                        auto it=std::ranges::find_if(rules.rules,[&](const auto& rule){
                            return group && rules.matchesGroup(*group,rule); });
                        if (it!=rules.rules.end()) {
                            if (threshold(it->through)) { it->changed=nowStamp(); saveJournal(); }
                        } else if (belt.effect>=kv::kEffectMin && belt.effect<=kv::kEffectMax) {
                            std::vector<int> ids(group->ids.begin(),group->ids.begin()+4-group->duplicates);
                            if (ImGui::Button("Исключать") && rules.addRule(ids,belt.effect,true)) { rules.rules.back().changed=nowStamp(); saveJournal(); }
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Роллить эту группу до %d%% включительно. Порог можно изменить.",belt.effect);
                        } else ImGui::TextDisabled("Нет %%");
                    }
                    if (showPrices) {
                        ImGui::TableSetColumnIndex(4);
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
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("История")) {
            ImGui::TextWrapped("Учёт проданных Mageblood из истории trade-сайта pathofexile2.com. Куки нужны при первом запуске и когда истечёт: F12 → Application → Cookies → https://pathofexile2.com → значения POESESSID и cf_clearance вносятся в отдельные поля (или скопируйте всю строку Cookie и нажмите «Из буфера» — она разложит по полям). Хранятся зашифрованными (DPAPI) в %%APPDATA%%\\MagebloodReroller\\session.dp и cfclearance.dp.");
            ImGui::SetNextItemWidth(320.0f);
            ImGui::InputText("POESESSID##session",essidInput,sizeof(essidInput),ImGuiInputTextFlags_Password);
            ImGui::SetNextItemWidth(320.0f);
            ImGui::InputText("cf_clearance##session",cfInput,sizeof(cfInput),ImGuiInputTextFlags_Password);
            if (ImGui::Button("Открыть сайт##cookie"))
                ShellExecuteW(nullptr,L"open",L"https://pathofexile2.com/trade/history",nullptr,nullptr,SW_SHOWNORMAL);
            ImGui::SameLine();
            if (ImGui::Button("Из буфера##cookie")) {
                std::string poe,cf;
                if (readClipboardCookie(poe,cf)) {
                    // длина проверяется до копирования: буферы фиксированные
                    if (poe.size()>=sizeof(essidInput) || cf.size()>=sizeof(cfInput)) {
                        sessionStatus="Строка Cookie из буфера длиннее полей — внесите куки вручную";
                    } else {
                        memcpy(essidInput,poe.c_str(),poe.size()+1);
                        memcpy(cfInput,cf.c_str(),cf.size()+1);
                        sessionStatus="Куки взяты из буфера — нажмите «Сохранить сессию»";
                    }
                } else {
                    sessionStatus="В буфере нет POESESSID/cf_clearance — скопируйте их с pathofexile2.com";
                }
            }
            if (ImGui::Button("Сохранить сессию")) {
                if (!session::validCookie(essidInput)) {
                    sessionStatus="Некорректный POESESSID: 16–4096 печатных символов";
                } else if (cfInput[0] && !session::validCookie(cfInput)) {
                    sessionStatus="Некорректный cf_clearance: 16–4096 печатных символов";
                } else {
                    try {
                        session::savePair(dataFolder,essidInput,cfInput);
                        sessionEssid=essidInput;
                        sessionCf=cfInput;
                        market.essid=tradeAuth?sessionEssid:std::string();
                        sessionStatus="Cookie-сессия сохранена";
                    } catch (...) { sessionStatus="Не удалось сохранить сессию (DPAPI)"; }
                }
                SecureZeroMemory(essidInput,sizeof(essidInput));
                SecureZeroMemory(cfInput,sizeof(cfInput));
            }
            if (!sessionEssid.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(green,"Сохранена");
                ImGui::SameLine();
                if (ImGui::Button("Отключить##session")) {
                    session::remove(dataFolder);
                    sessionEssid.clear();
                    sessionCf.clear();
                    market.essid.clear();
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
            if (section("Продажи по пользователям",sectionHistOpen)) {
                ImGui::Indent(8.0f);
                auto sorted=historySales;
                std::ranges::sort(sorted,[](const auto& a,const auto& b){return a.time>b.time;});
                std::map<std::string,std::vector<const history::Sale*>> byOwner;
                for (const auto& sale:sorted) byOwner[sale.owner].push_back(&sale);
                auto rows=sales::summarize(historySales,historyPrices);
                if (rows.empty()) ImGui::TextDisabled("Продаж ещё нет");
                else {
                    int noBaseTotal=0;
                    for (const auto& row:rows) noBaseTotal+=row.noBase;
                    ImGui::TextDisabled("%d пользователя · %d продаж · без базы: %d",
                        int(rows.size()),int(historySales.size()),noBaseTotal);
                    // ячейки фиксированной ширины: появление четвёртого пользователя не переворачивает вёрстку
                    const float avail=ImGui::GetContentRegionAvail().x;
                    const int cells=avail>=760?3:(avail>=500?2:1);
                    const float gap=12.0f;
                    const float cellWidth=(avail-float(cells-1)*gap)/float(cells);
                    const float originX=ImGui::GetCursorPosX();
                    auto nickFor=[&](const std::string& owner){
                        if (owner.empty()) return std::string("Без аккаунта");
                        auto it=historyNicks.find(owner);
                        if (it!=historyNicks.end() && !it->second.empty()) return it->second;
                        return owner.substr(0,8);
                    };
                    for (size_t r=0;r<rows.size();r+=size_t(cells)) {
                        // шапка над прокруткой: при прокрутке тела имя и общий профит остаются на месте
                        for (int c=0;c<cells && r+size_t(c)<rows.size();++c) {
                            const auto& row=rows[r+size_t(c)];
                            ImGui::SetCursorPosX(originX+float(c)*(cellWidth+gap));
                            ImGui::PushID(c);
                            ImGui::TextUnformatted(nickFor(row.owner).c_str());
                            ImGui::SameLine(originX+float(c)*(cellWidth+gap)+cellWidth-ImGui::CalcTextSize(
                                row.priced?signedAmount(row.profit).c_str():"—").x);
                            if (row.priced) ImGui::PushStyleColor(ImGuiCol_Text,row.profit>0?green:(row.profit<0?red:ImGui::GetStyleColorVec4(ImGuiCol_Text)));
                            ImGui::TextUnformatted(row.priced?signedAmount(row.profit).c_str():"—");
                            if (row.priced) ImGui::PopStyleColor();
                            ImGui::PopID();
                        }
                        // тела ячеек прибиты к одному Y: BeginChild двигает курсор, и без
                        // SetCursorPos следующая ячейка рисовалась бы под предыдущей
                        const float bodyY=ImGui::GetCursorPosY();
                        for (int c=0;c<cells && r+size_t(c)<rows.size();++c) {
                            const auto& row=rows[r+size_t(c)];
                            // ключ ячейки — индекс в строке, а не uid: пустой владелец и uid «ownerless»
                            // иначе получили бы один и тот же идентификатор окна
                            ImGui::SetCursorPos(ImVec2(originX+float(c)*(cellWidth+gap),bodyY));
                            ImGui::PushID(int(r+size_t(c)));
                            ImGui::BeginChild("##user",ImVec2(cellWidth,210.0f),true);
                            const auto& list=byOwner[row.owner];
                            const size_t limit=(std::min)(list.size(),size_t(appConfig.historyPageSize)*size_t(histShown[row.owner]+1));
                            for (size_t i=0;i<limit;++i) {
                                const auto& sale=*list[i];
                                const auto when=sale.time.size()>=10?sale.time.substr(0,10):sale.time;
                                const std::string effect=sale.effect>=0?" · "+std::to_string(sale.effect)+"%":"";
                                const auto base=resolveBase(sale);
                                const bool priced=base>0 && sales::isDivine(sale.currency);
                                const std::string gain=priced?signedAmount(sale.amount-base):"—";
                                ImGui::TextDisabled("%s  %s %s  %s%s",when.c_str(),formatAmount(sale.amount).c_str(),
                                    sale.currency.c_str(),gain.c_str(),effect.c_str());
                                if (sale.hasLegacy) drawChips(sale.legacy,cellWidth-24.0f);
                            }
                            if (list.size()>limit) {
                                const std::string more="Показать ещё (осталось "+std::to_string(list.size()-limit)+")##more";
                                if (ImGui::SmallButton(more.c_str())) ++histShown[row.owner];
                            }
                            ImGui::EndChild();
                            ImGui::PopID();
                        }
                        ImGui::Dummy(ImVec2(0,210.0f+gap));
                    }
                }
                ImGui::Unindent(8.0f);
            }
            ImGui::Separator();
            ImGui::TextUnformatted("Синхронизация продаж между друзьями (Firebase)");
            if (account.uid.empty()) {
                ImGui::TextWrapped("Каждый участник получает учётную запись Firebase (email и пароль) и Web API key проекта magebloodselled. Данные хранятся зашифрованными (DPAPI) в %%APPDATA%%\\MagebloodReroller\\firebase.dp.");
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
                        syncTask=std::async(std::launch::async,salesync::sync,pending,std::string(fbEmail),std::string(fbPassword),historySales,salesync::Sample{});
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
                // ##firebase обязателен: у cookie-сессии выше такая же кнопка «Отключить»,
                // при одинаковых ID срабатывала бы первая (FAQ ImGui: ID collision)
                if (ImGui::Button("Отключить##firebase")) {
                    account={};
                    discardSync=syncTask.valid();
                    priceQueue={};
                    syncStatus="Firebase отключён";
                    try { salesync::saveAccount(dataFolder,{}); }
                    catch (const std::exception& e) { syncStatus="Firebase отключён, но firebase.dp не удалён — при следующем запуске аккаунт вернётся. "+std::string(e.what()); }
                }
            }
            if (!syncStatus.empty()) ImGui::TextWrapped("%s",syncStatus.c_str());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Система")) {
            for (auto& b:belts) ImGui::TextWrapped("%s",b.raw.c_str());
            ImGui::TextDisabled("Сырые строки поясов для отладки; полный лог — %%APPDATA%%\\MagebloodReroller\\debug.log.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        }
    }
};
}
extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new Roller; }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("MagebloodRoller","Mageblood Reroller",POEFIXER_PLUGIN_VERSION,"Nik","Automated rerolls with budget controls.")
