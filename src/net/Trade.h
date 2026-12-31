#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/Constants.h"
#include <windows.h>
#include "core/PriceRules.h"
#include "net/TradeBudget.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winhttp.h>
#include <future>
#include <memory>
#include <string>
#include <cmath>
#pragma comment(lib,"winhttp.lib")
#pragma comment(lib,"runtimeobject.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"oleaut32.lib")

namespace pricing {
using Json=winrt::Windows::Data::Json::JsonObject;
using Array=winrt::Windows::Data::Json::JsonArray;
inline std::string tradeBody(const Filter& f) {
    std::string required=R"({"id":")"+appConfig.statIdCharmSlots+R"(","value":{"min":)"+std::to_string(f.charmMin)+"}}";
    if (f.effectMin) required+=R"(,{"id":")"+appConfig.statIdEffect+R"(","value":{"min":)"+std::to_string(f.effectMin)+(f.exact?",\"max\":"+std::to_string(f.effectMin):"")+"}}";
    std::string count;
    int d=f.group.duplicates;
    for (int id:f.group.ids) {
        if (id<0) break;
        auto base=R"({"id":")"+appConfig.statIdLegacyPrefix+std::to_string(id)+R"(","value":{)";
        required+=","+base+(d==3?"\"min\":4":"")+"}}";
        if (d==1 || d==2) {
            if (!count.empty()) count+=",";
            count+=base+"\"min\":1}},"+base+"\"min\":2}},"+base+(d==1?"\"max\":2}}":"\"min\":3}}");
        }
    }
    auto stats=R"({"type":"and","filters":[)"+required+"]}";
    if (!count.empty()) stats+=R"(,{"type":"count","value":{"min":)"+std::to_string(d==1?7:4)+R"(},"filters":[)"+count+"]}";
    return R"({"query":{"status":{"option":"securable"},"name":"Mageblood","type":"Utility Belt","stats":[)"+stats+R"(],"filters":{"trade_filters":{"filters":{"price":{"option":"divine"}}}}},"sort":{"price":"asc"}})";
}
inline std::wstring encode(std::string_view s) {
    std::wstring out;
    for (unsigned char c:s) {
        if ((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_') out+=c;
        else {out+=L'%'; out+=L"0123456789ABCDEF"[c>>4];out+=L"0123456789ABCDEF"[c&15];}
    }
    return out;
}
struct Reply {
    std::vector<std::string> leagues;
    std::optional<double> amount;
    std::string error,details;
    unsigned delay=kv::kDefaultDelayMs,found=0;
    bool offline=false,rate=false;
    uint64_t elapsed=0;
};
}
#include "net/TradeProxy.h"
namespace pricing {
// Запрос к трейду: пустой essid — анонимно; с essid — с кукой аккаунта (GGG поднимает лимит сложности для авторизованных).
inline std::wstring tradeHeaders(const std::string& essid) {
    std::wstring out=L"Accept: application/json\r\nContent-Type: application/json\r\n";
    if (!essid.empty()) out+=L"Cookie: POESESSID="+winrt::to_hstring(essid)+L"\r\n";
    return out;
}
struct Client {
    std::string proxy;
    std::string essid;
    using Handle=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
    Reply& reply;
    Handle session{WinHttpOpen(kv::kUserAgentW.data(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle};
    Handle server{WinHttpConnect(session.get(),appConfig.tradeHost.c_str(),443,0),WinHttpCloseHandle};
    Json request(std::wstring path,std::string body={}) {
        if (!proxy.empty()) {
            auto json=Json::Parse(winrt::to_hstring(proxyRequest(reply,proxy,path,body,essid)));
            if (json.HasKey(L"error")) throw std::runtime_error("Ошибка поиска на трейде");
            return json;
        }
        Handle req{WinHttpOpenRequest(server.get(),body.empty()?L"GET":L"POST",(appConfig.tradeApiPrefix+path).c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle};
        DWORD flags=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES;
        auto headers=tradeHeaders(essid);
        if (!req || !WinHttpSetOption(req.get(),WINHTTP_OPTION_DISABLE_FEATURE,&flags,sizeof(flags)) ||
            !WinHttpSetTimeouts(req.get(),appConfig.tradeTimeouts[0],appConfig.tradeTimeouts[1],appConfig.tradeTimeouts[2],appConfig.tradeTimeouts[3]) ||
            !WinHttpSendRequest(req.get(),headers.c_str(),-1,body.empty()?nullptr:body.data(),DWORD(body.size()),DWORD(body.size()),0) ||
            !WinHttpReceiveResponse(req.get(),nullptr)) {
            auto err=GetLastError();
            reply.offline=err==ERROR_WINHTTP_TIMEOUT || err==ERROR_WINHTTP_CANNOT_CONNECT || err==ERROR_WINHTTP_NAME_NOT_RESOLVED || err==ERROR_WINHTTP_CONNECTION_ERROR;
            throw std::runtime_error("Трейд недоступен");
        }
        DWORD code=0,size=sizeof(code);
        WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&size,nullptr);
        if (code!=200) {
            DWORD retry=0;size=sizeof(retry);
            WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&retry,&size,nullptr);
            checkStatus(reply,code,retry);
        }
        wchar_t limits[512]{},state[512]{};
        size=sizeof(limits);
        if (WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_CUSTOM,L"X-Rate-Limit-Ip",limits,&size,nullptr)) {
            size=sizeof(state);
            if (WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_CUSTOM,L"X-Rate-Limit-Ip-State",state,&size,nullptr)) {
                pricing::limits(reply,limits,state);
            }
        }
        std::string data;
        char buffer[8192];DWORD n;
        do {
            if (!WinHttpReadData(req.get(),buffer,sizeof(buffer),&n) || data.size()+n>appConfig.maxTradeReply) throw std::runtime_error("Ошибка чтения трейда");
            data.append(buffer,n);
        } while (n);
        auto json=Json::Parse(winrt::to_hstring(data));
        if (json.HasKey(L"error")) throw std::runtime_error("Ошибка поиска на трейде");
        return json;
    }
};
inline std::optional<double> cheapest(const Array& rows,std::string* details=nullptr) {
    std::optional<double> best;
    auto note=[&](const std::string& reason) { if (details) *details+=" "+reason; };
    for (const auto& row:rows) {
        if (row.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) { note("invalid"); continue; }
        auto entry=row.GetObject();
        if (entry.GetNamedBoolean(L"gone",false)) { note("gone"); continue; }
        auto listing=entry.GetNamedObject(L"listing",nullptr);
        auto price=listing?listing.GetNamedObject(L"price",nullptr):Json{nullptr};
        if (!price) { note("unpriced"); continue; }
        auto currency=price.GetNamedString(L"currency",L"");
        if (currency!=L"divine") { note("other:"+winrt::to_string(currency)); continue; }
        double v=price.GetNamedNumber(L"amount",0);
        if (!(v>0 && std::isfinite(v))) { note("invalid-amount"); continue; }
        note("divine");
        if (!best || v<*best) best=v;
    }
    return best;
}
inline const std::string& baselineBody() {
    static const std::string fallback{kv::kBaselineBody};
    return appConfig.baselineBody.empty()?fallback:appConfig.baselineBody;
}
inline Reply lookup(std::string league,Filter filter,std::string route,const std::string* body=nullptr,std::string essid={}) {
    Reply r;
    auto started=GetTickCount64();
    try {
        winrt::init_apartment();
        struct Exit { ~Exit(){winrt::clear_factory_cache();winrt::uninit_apartment();} } exit;
        Client c{std::move(route),std::move(essid),r};
        if (league.empty()) {
            for (auto v:c.request(L"data/leagues").GetNamedArray(L"result")) {
                auto obj=v.GetObject();
                if (winrt::to_string(obj.GetNamedString(L"realm",L""))==appConfig.tradeRealm) r.leagues.push_back(winrt::to_string(obj.GetNamedString(L"id")));
            }
            if (r.leagues.empty()) throw std::runtime_error("Нет списка лиг");
            r.delay=0;
        } else {
            auto search=c.request(L"search/"+encode(league),body?*body:tradeBody(filter));
            auto ids=search.GetNamedArray(L"result");
            r.found=ids.Size();
            std::wstring list;
            for (unsigned i=0;i<ids.Size() && i<unsigned(appConfig.fetchLotLimit);++i) {
                if (i) list+=L',';
                list+=encode(winrt::to_string(ids.GetStringAt(i)));
            }
            if (!list.empty()) {
                auto query=encode(winrt::to_string(search.GetNamedString(L"id")));
                auto rows=c.request(L"fetch/"+list+L"?query="+query).GetNamedArray(L"result");
                r.amount=cheapest(rows,body?&r.details:nullptr);
            }
        }
    } catch (const std::runtime_error& e) { r.error=e.what(); }
      catch (...) { r.error="Не удалось прочитать ответ трейда"; }
    if (!r.error.empty()) r.delay=unsigned((std::max)(uint64_t(r.delay),uint64_t(appConfig.statusOtherMs)));
    r.elapsed=GetTickCount64()-started;
    return r;
}
inline bool needsMarket(bool showPrices,bool connected,bool bagReady) {
    return connected || (showPrices && bagReady);
}

struct Market {
    bool freshBase=false;
    struct Quote {Filter filter;std::optional<double> amount;uint64_t expires;};
    std::vector<Quote> cache;
    std::optional<double> base;
    uint64_t baseNext=0;
    bool pendingBase=false;
    std::string pendingRoute;
    uint64_t requestId=0;
    std::string league,error,pendingLeague,baseError;
    std::vector<std::string> leagues;
    Filter pending{};
    std::future<Reply> task;
    uint64_t next=0;
    BudgetStore store;
    int mode=0;
    std::string addresses;
    std::string essid;   // кука аккаунта для авторизованных запросов; пуста — анонимно
    Routes pool{""};
    struct Health { uint64_t elapsed=0,retryAt=0; bool checked=false,success=false; };
    std::vector<Health> health{Health{}};
    size_t cursor=0;
    size_t pick(uint64_t now) {
        size_t start=mode==3?cursor:0;
        auto t=Budget::now();
        for (size_t i=0;i<pool.size();++i) {
            size_t idx=(start+i)%pool.size();
            if (health[idx].retryAt>now) continue;
            if (store.get(pool[idx]).until(t)) continue;
            return idx;
        }
        return pool.size();
    }
    bool changed=false;
    std::string dbgDispatch,dbgReply;
    std::string debugLine() const {
        auto t=Budget::now();
        const Budget* b=pool.empty()?nullptr:store.find(pool[cursor]);
        return "task="+std::to_string(task.valid())+" leagues="+std::to_string(leagues.size())+
            " cache="+std::to_string(cache.size())+" cursor="+std::to_string(cursor)+
            " retryAt="+std::to_string(pool.empty()?0:health[cursor].retryAt)+
            " budget5m="+(b?std::to_string(b->used(t,300)):"0")+
            " until="+(b?std::to_string(b->until(t)):"0");
    }
    void configure(int value,std::string text) {
        mode=value;
        pool=routes(mode,text).value_or(Routes{});
        if (routes(1,text)) addresses=std::move(text);
        else if (mode) addresses.clear();
        cursor=0;
        health.assign(pool.size(),Health{});
        changed=task.valid();
    }
    void stop(){if(task.valid()) task.wait();}
    void finish(uint64_t now) {
        if (!task.valid() || task.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        auto r=task.get();
        const bool noBase=pendingBase && r.error.empty() && (!r.amount || !(*r.amount>0 && *r.amount<appConfig.maxPrice));
        if (noBase) r.error="Нет подходящей цены базы в Divine Orb";
        dbgReply="reply id="+std::to_string(requestId)+" error='"+r.error+"' delay="+std::to_string(r.delay)+
            " offline="+std::to_string(r.offline)+" rate="+std::to_string(r.rate)+" ids="+std::to_string(r.found)+
            " amount="+(r.amount?std::to_string(*r.amount):"-")+r.details;
        if (r.rate) {
            auto& pause=store.get(pendingRoute).pause;
            pause=(std::max)(pause,Budget::now()+(r.delay+999)/1000+1);
            store.save();
        }
        if (!changed && !pool.empty()) {
            health[cursor]={r.elapsed,r.offline?now+appConfig.offlinePauseMs:0,true,r.error.empty()};
            if (r.rate) health[cursor].retryAt=(std::max)(health[cursor].retryAt,now+r.delay+1000);
            // Ошибка маршрута (не пустая база — она не вина маршрута): backoff вдвое дольше
            // интервала повтора ошибки, иначе «резерв при сбое» залипал бы на одном маршруте
            else if (!noBase && !r.error.empty()) health[cursor].retryAt=(std::max)(health[cursor].retryAt,now+2*appConfig.statusOtherMs);
            if (r.offline && r.delay==appConfig.statusOtherMs && pick(now)<pool.size()) r.delay=int(appConfig.defaultDelayMs);
            if (r.offline || r.rate || (r.error.empty() && mode==3 && !pendingLeague.empty()))
                cursor=(cursor+1)%pool.size();
        }
        changed=false;
        next=now+(r.offline||r.rate?appConfig.defaultDelayMs:r.delay);error=r.error;
        if (pendingBase) {
            if (pendingLeague==league) {
                if (error.empty()) {
                    base=r.amount;
                    freshBase=base && *base>0 && *base<appConfig.maxPrice;
                }
                baseError=error;
                baseNext=now+(error.empty()?appConfig.baseRefreshMs:noBase?(std::max)(uint64_t(appConfig.baseFallbackMs),uint64_t(r.delay)):r.delay);
            }
            return;
        }
        if (!error.empty()) return;
        if (pendingLeague.empty()) {
            leagues=std::move(r.leagues);
            if (std::ranges::find(leagues,league)==leagues.end()) {
                auto it=std::ranges::find_if(leagues,[&](const auto& l){
                    for (const auto& skip:appConfig.skipLeagues) if (l==skip || l.starts_with(skip)) return true;
                    return false;});
                select(it==leagues.end()?leagues.front():*it);
            }
        } else if (pendingLeague==league) cache.push_back({pending,r.amount,now+appConfig.quoteTtlMs});
    }
    void select(std::string value){league=std::move(value);cache.clear();error.clear();baseError.clear();base.reset();freshBase=false;baseNext=0;}
    const Quote* find(const Filter& f,uint64_t now) const {
        for (auto& q:cache) if (q.filter==f && now<q.expires) return &q;
        return nullptr;
    }
    Filter resolve(Filter f,uint64_t now) const {
        if (f.exact && f.effectMin<50) {
            auto q=find(f,now);
            if (q && !q->amount) {
                ++f.effectMin;
                f.exact=false;
            }
        }
        return f;
    }
    std::optional<double> price(const Filter& f,uint64_t now) const {
        auto q=find(resolve(f,now),now);return q?q->amount:std::nullopt;
    }
    std::string waiting(const Filter& filter,uint64_t now) const {
        if (task.valid() && !pendingBase && !pendingLeague.empty() && pendingLeague==league && pending==filter) return "Loading";
        if (pool.empty()) return "ERR";
        auto t=Budget::now();
        uint64_t earliest=0;
        for (size_t i=0;i<pool.size();++i) {
            auto b=store.find(pool[i]);
            if (!b || b->pause<=t) return task.valid() || error.empty()?"...":"ERR";
            auto seconds=b->pause-t;
            if (health[i].retryAt>now) seconds=(std::max)(seconds,(health[i].retryAt-now+999)/1000);
            if (!earliest || seconds<earliest) earliest=seconds;
        }
        return "429 "+std::to_string(earliest/60)+":"+(earliest%60<10?"0":"")+std::to_string(earliest%60);
    }
    template<class Belts> void update(const Belts& belts,const roller::Rules& rules,uint64_t now,bool quoteBelts) {
        if (!quoteBelts && !leagues.empty() && now<baseNext) return;
        if (task.valid() || now<next) return;
        auto selected=pick(now);
        if (selected==pool.size()) return;
        cursor=selected;
        std::erase_if(cache,[&](auto& q){return q.expires<=now;});
        pendingLeague=leagues.empty()?"":league;
        pendingBase=!pendingLeague.empty() && now>=baseNext;
        std::string details;
        if (!pendingLeague.empty() && !pendingBase) {
            bool found=false;
            for (auto& b:belts) {
                if (!b.eligible || !b.readable || rules.decide(b.values,b.effect)!=roller::Keep) continue;
                const auto belt=b.mageblood();
                for (bool exact:{false,true}) {
                    auto f=filterFor(belt,exact);
                    if (!f) continue;
                    auto target=resolve(*f,now);
                    if (!find(target,now)) {
                        pending=target;
                        details=" legacy=";
                        for (int id:b.values) details+=std::to_string(id)+",";
                        details.pop_back();
                        details+=" effect="+std::to_string(b.effect)+" effectMin="+std::to_string(pending.effectMin)+
                            " exact="+std::to_string(pending.exact)+" charms="+std::to_string(pending.charmMin);
                        found=true;
                        break;
                    }
                }
                if (found) break;
            }
            if (!found) return;
        }
        pendingRoute=pool[cursor];
        if (!pendingLeague.empty()) {
            store.get(pendingRoute).reserve();
            store.save();
        }
        dbgDispatch="dispatch id="+std::to_string(++requestId)+" route="+std::to_string(cursor)+
            " kind="+(pendingLeague.empty()?"leagues":pendingBase?"base":"belt")+" league="+pendingLeague+details;
        try {task=std::async(std::launch::async,lookup,pendingLeague,pending,pendingRoute,pendingBase?&baselineBody():nullptr,essid);}
        catch (...) {error="Не удалось запустить поиск";next=now+appConfig.retryTradeStartMs;}
    }
};
}
