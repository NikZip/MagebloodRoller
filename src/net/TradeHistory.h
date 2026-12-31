#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/Constants.h"
#include "core/SalesSummary.h"
#include "net/Trade.h"
#include "core/Roll.h"
#include <cctype>
#include <charconv>
#include <roapi.h>
#include <filesystem>
#include <map>
#include <set>

namespace history {
using Json=pricing::Json;
using Array=pricing::Array;
using Value=winrt::Windows::Data::Json::JsonValue;

struct Sale {
    std::string key;
    std::string time;
    int ilvl=0;
    std::string league;
    roller::Legacy legacy{};
    bool hasLegacy=false;
    int effect=-1;
    int charms=0;
    double amount=0;
    std::string currency;
    double base=0;
    std::string owner;   // uid владельца продажи из Firebase; пусто — «без аккаунта»
    constexpr std::optional<roller::Mageblood> mageblood() const {
        return hasLegacy?roller::makeMageblood(legacy,effect):std::nullopt;
    }
    constexpr bool operator==(const Sale&) const=default;
};

inline std::string lower(std::string_view s) {
    std::string out(s);
    for (size_t i=0;i<out.size();++i) {
        const unsigned char c=static_cast<unsigned char>(out[i]);
        if (c<0x80) { out[i]=char(std::tolower(c)); continue; }
        // А-Я и Ё в нижний регистр: побайтовый tolower кириллицу не трогает, и поиск по русскому
        // становится регистрозависимым. Прочие не-ASCII байты остаются как есть.
        if (i+1<out.size() && (c==0xD0 || c==0xD1)) {
            const unsigned char next=static_cast<unsigned char>(out[i+1]);
            if ((next&0xC0)==0x80) {
                int cp=((c&0x1F)<<6)|(next&0x3F);
                if (cp>=0x410 && cp<=0x42F) cp+=0x20;
                else if (cp==0x401) cp=0x451;
                out[i]=char(0xC0|(cp>>6));
                out[i+1]=char(0x80|(cp&0x3F));
                ++i;
            }
        }
    }
    return out;
}

// "[LegacyOfSilver|Silver]" -> "Silver", "[Charm]" -> "Charm"; plain text passes through
inline std::wstring stripTags(std::wstring_view text) {
    std::wstring out;
    size_t open=std::wstring_view::npos, bar=open;
    for (size_t i=0;i<text.size();++i) {
        auto c=text[i];
        if (open==std::wstring_view::npos) {
            if (c==L'[') open=i;
            else out+=c;
        } else if (c==L'|') bar=i;
        else if (c==L']') {
            auto start=bar==std::wstring_view::npos?open+1:bar+1;
            out.append(text,start==std::wstring_view::npos?i:start,i-start);
            open=bar=std::wstring_view::npos;
        }
    }
    return out;
}

inline int readInt(std::wstring_view text,size_t& pos,int limit) {
    int value=0;
    bool digits=false;
    for (;pos<text.size();++pos) {
        if (!std::isdigit(static_cast<unsigned char>(text[pos]))) break;
        value=value*10+(text[pos]-'0');
        digits=true;
        if (value>limit) break;
    }
    return digits?value:-1;
}

// боевая история отдаёт моды объектами {"description":"..."}, старые — строками
inline std::wstring modText(winrt::Windows::Data::Json::IJsonValue mod) {
    if (mod.ValueType()==winrt::Windows::Data::Json::JsonValueType::String) return std::wstring(winrt::to_hstring(mod.GetString()));
    if (mod.ValueType()==winrt::Windows::Data::Json::JsonValueType::Object) {
        auto obj=mod.GetObject();
        auto text=obj.GetNamedString(L"description",L"");
        if (text.empty()) text=obj.GetNamedString(L"text",L"");
        return std::wstring(text);
    }
    return {};
}

inline int legacyId(std::string_view text) {
    auto name=lower(text);
    if (name.starts_with(appConfig.thePrefix)) name=std::string_view(name).substr(appConfig.thePrefix.size());
    for (auto entry:roller::knownLegacy)
        if (name==lower(entry.name)) return entry.id;
    return -1;
}

inline void collectLegacies(const Array& mods,std::vector<int>& found) {
    const auto prefix=appConfig.modLegacyPrefix;
    for (const auto& mod:mods) {
        auto text=lower(winrt::to_string(stripTags(modText(mod))));
        size_t pos=0;
        while ((pos=text.find(prefix,pos))!=std::string::npos) {
            auto name=std::string_view(text).substr(pos+prefix.size());
            while (!name.empty() && (name.back()==' ' || name.back()=='\r' || name.back()=='\n' || name.back()=='\t')) name.remove_suffix(1);
            auto id=legacyId(name);
            if (id>=0) found.push_back(id);
            pos+=prefix.size();
        }
    }
}

inline int parseEffect(const Array& mods) {
    const auto marker=winrt::to_hstring(appConfig.modMarkerEffect);
    for (const auto& mod:mods) {
        auto text=stripTags(modText(mod));
        auto pos=std::wstring_view(text).find(std::wstring_view(marker));
        if (pos==std::wstring_view::npos) continue;
        pos+=marker.size();
        auto value=readInt(text,pos,100);
        if (value<0 || value<kv::kEffectMin || value>kv::kEffectMax) continue;
        if (pos<text.size() && text[pos]==L'%') return value;
    }
    return -1;
}

inline int parseCharms(const Array& implicits) {
    const auto marker=winrt::to_hstring(appConfig.modHasPrefix);
    const auto slot=winrt::to_hstring(appConfig.modMarkerCharmSlot);
    for (const auto& mod:implicits) {
        auto text=stripTags(modText(mod));
        if (!std::wstring_view(text).starts_with(std::wstring_view(marker))) continue;
        size_t pos=marker.size();
        auto value=readInt(text,pos,10);
        if (value<=0) continue;
        if (std::wstring_view(text).substr(pos).starts_with(std::wstring_view(slot))) return value;
    }
    return 0;
}

inline bool isMageblood(const Json& item) {
    auto name=winrt::to_string(item.GetNamedString(L"name",L""));
    for (const auto& known:appConfig.magebloodNames) if (name==known) return true;
    return false;
}

inline std::optional<Sale> parseSale(const Json& entry) {
    Sale sale;
    sale.key=winrt::to_string(entry.GetNamedString(L"item_id",L""));
    sale.time=winrt::to_string(entry.GetNamedString(L"time",L""));
    if (sale.key.empty() || sale.time.size()>40) return std::nullopt;
    sale.key+=("|"+sale.time);
    auto price=entry.GetNamedObject(L"price",nullptr);
    if (!price || price.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) return std::nullopt;
    sale.amount=price.GetNamedNumber(L"amount",0);
    sale.currency=winrt::to_string(price.GetNamedString(L"currency",L""));
    if (!(sale.amount>0 && sale.amount<=appConfig.maxAmount && std::isfinite(sale.amount)) || sale.currency.size()>64) return std::nullopt;
    auto item=entry.GetNamedObject(L"item",nullptr);
    if (!item || item.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) return std::nullopt;
    if (!isMageblood(item)) return std::nullopt;
    sale.ilvl=int(item.GetNamedNumber(L"ilvl",0));
    sale.league=winrt::to_string(item.GetNamedString(L"league",L""));
    std::vector<int> found;
    for (const wchar_t* key:{L"explicitMods",L"fracturedMods",L"craftedMods",L"desecratedMods"})
        collectLegacies(item.GetNamedArray(key,Array()),found);
    if (found.size()==4) {
        std::ranges::sort(found);
        sale.hasLegacy=true;
        std::copy(found.begin(),found.end(),sale.legacy.begin());
        sale.effect=parseEffect(item.GetNamedArray(L"explicitMods",Array()));
        sale.charms=parseCharms(item.GetNamedArray(L"implicitMods",Array()));
    }
    return sale;
}

inline std::vector<Sale> parseHistory(winrt::hstring text) {
    std::vector<Sale> sales;
    auto root=Json::Parse(text);
    for (const auto& entry:root.GetNamedArray(L"result",Array())) {
        if (entry.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) continue;
        if (auto sale=parseSale(entry.GetObject())) sales.push_back(std::move(*sale));
    }
    return sales;
}

inline void put(Json& json,const wchar_t* key,const std::string& value) {
    json.SetNamedValue(key,Value::CreateStringValue(winrt::to_hstring(value)));
}
inline void put(Json& json,const wchar_t* key,int value) {
    json.SetNamedValue(key,Value::CreateNumberValue(value));
}
inline Json serialize(const Sale& sale) {
    Json json;
    put(json,L"key",sale.key);
    put(json,L"time",sale.time);
    put(json,L"ilvl",sale.ilvl);
    put(json,L"league",sale.league);
    put(json,L"effect",sale.effect);
    put(json,L"charms",sale.charms);
    json.SetNamedValue(L"amount",Value::CreateNumberValue(sale.amount));
    put(json,L"currency",sale.currency);
    json.SetNamedValue(L"base",Value::CreateNumberValue(sale.base));
    Array legacy;
    for (int id:sale.legacy) legacy.Append(Value::CreateNumberValue(id));
    json.SetNamedValue(L"legacy",legacy);
    json.SetNamedValue(L"hasLegacy",Value::CreateBooleanValue(sale.hasLegacy));
    // пустого владельца не пишем: старые файлы не обрастают полем, а чтение его и так пропускает
    if (!sale.owner.empty()) put(json,L"owner",sale.owner);
    return json;
}
inline bool deserialize(const Json& json,Sale& sale) {
    sale.key=winrt::to_string(json.GetNamedString(L"key",L""));
    sale.time=winrt::to_string(json.GetNamedString(L"time",L""));
    sale.ilvl=int(json.GetNamedNumber(L"ilvl",0));
    sale.league=winrt::to_string(json.GetNamedString(L"league",L""));
    sale.effect=int(json.GetNamedNumber(L"effect",-1));
    sale.charms=int(json.GetNamedNumber(L"charms",0));
    sale.amount=json.GetNamedNumber(L"amount",0);
    sale.currency=winrt::to_string(json.GetNamedString(L"currency",L""));
    sale.base=json.GetNamedNumber(L"base",0);
    sale.hasLegacy=json.GetNamedBoolean(L"hasLegacy",false);
    sale.owner=winrt::to_string(json.GetNamedString(L"owner",L""));
    auto legacy=json.GetNamedArray(L"legacy",Array());
    sale.legacy.fill(-1);
    if (sale.key.empty() || sale.time.empty() || legacy.Size()!=4 ||
        !(sale.amount>0 && sale.amount<=appConfig.maxAmount) || sale.currency.size()>64 ||
        sale.owner.size()>128 || !(sale.base>=0 && sale.base<=appConfig.maxAmount)) return false;
    for (unsigned i=0;i<4;++i) {
        double v=legacy.GetNumberAt(i);
        if (!(v>=-1 && v<=65535 && v==std::floor(v))) return false;
        sale.legacy[i]=int(v);
    }
    return true;
}

inline std::filesystem::path cacheFile(const std::filesystem::path& dir) { return dir/L"sales_cache.json"; }

struct CacheApartment {
    CacheApartment() {
        auto hr=RoInitialize(RO_INIT_MULTITHREADED);
        if (hr==RPC_E_CHANGED_MODE) hr=RoInitialize(RO_INIT_SINGLETHREADED);
        winrt::check_hresult(hr);
    }
    ~CacheApartment() { RoUninitialize(); }
};

inline void saveCache(const std::filesystem::path& dir,const std::vector<Sale>& sales,
                      const std::map<std::string,std::string>& nicks={}) {
    CacheApartment apartment;
    Array rows;
    for (const auto& sale:sales) rows.Append(serialize(sale));
    Json root;
    root.SetNamedValue(L"version",Value::CreateNumberValue(1));
    root.SetNamedValue(L"sales",rows);
    if (!nicks.empty()) {
        Json names;
        for (const auto& entry:nicks) names.SetNamedValue(winrt::to_hstring(entry.first),Value::CreateStringValue(winrt::to_hstring(entry.second)));
        root.SetNamedValue(L"nicks",names);
    }
    auto target=cacheFile(dir);
    std::error_code ec;
    std::filesystem::create_directories(dir,ec);
    auto temp=target;
    temp+=L".tmp";
    std::ofstream out(temp,std::ios::binary|std::ios::trunc);
    auto text=winrt::to_string(root.Stringify());
    out.write(text.data(),std::streamsize(text.size()));
    out.close();
    if (ec || !out || !MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp,ec);
        throw std::runtime_error("Не удалось записать sales_cache.json");
    }
}

inline std::vector<Sale> loadCache(const std::filesystem::path& dir,std::string& error,
                                   std::map<std::string,std::string>* nicks=nullptr) {
    std::vector<Sale> sales;
    try {
    CacheApartment apartment;
    auto target=cacheFile(dir);
    std::error_code ec;
    if (!std::filesystem::exists(target,ec)) {
        if (ec) error="Недоступен sales_cache.json";
        return sales;
    }
    auto size=std::filesystem::file_size(target,ec);
    if (ec || size==0 || size>appConfig.maxCacheFile) { error="Повреждён sales_cache.json"; return sales; }
    std::ifstream in(target,std::ios::binary);
    std::string data(size,'\0');
    if (!in.read(data.data(),std::streamsize(size))) { error="Не читается sales_cache.json"; return sales; }
    try {
        auto root=Json::Parse(winrt::to_hstring(data));
        std::set<std::string> seen;
        for (const auto& row:root.GetNamedArray(L"sales")) {
            if (row.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) continue;
            Sale sale;
            if (!deserialize(row.GetObject(),sale) || !seen.insert(sale.key).second) continue;
            sales.push_back(std::move(sale));
        }
        // ники — необязательное поле: старый кэш их не содержит, и это не ошибка
        if (nicks) {
            try {
                for (const auto& row:root.GetNamedObject(L"nicks").GetObject())
                    if (row.Value().ValueType()==winrt::Windows::Data::Json::JsonValueType::String) {
                        const std::string nick=winrt::to_string(row.Value().GetString());
                        if (!nick.empty() && nick.size()<=64) nicks->emplace(winrt::to_string(row.Key()),nick);
                    }
            } catch (...) {}
        }
    } catch (...) { error="Повреждён sales_cache.json"; return {}; }
    return sales;
    } catch (...) { error="Не удалось прочитать кэш продаж"; return {}; }
}

// Возвращает число записей, которые изменились или добавились: по этому значению вызывающий
// решает, писать ли кэш — дополнение уже известной продажи число записей не меняет.
inline int merge(std::vector<Sale>& target,std::set<std::string>& keys,const std::vector<Sale>& incoming) {
    std::map<std::string,std::size_t> index;
    for (std::size_t i=0;i<target.size();++i) index.emplace(target[i].key,i);
    int touched=0;
    for (const auto& sale:incoming) {
        // известная продажа дополняется владельцем и базой: первая копия могла прийти без них
        if (auto it=index.find(sale.key); it!=index.end()) {
            const auto before=target[it->second];
            sales::fillKnown(target[it->second],sale);
            if (target[it->second]!=before) ++touched;
            continue;
        }
        keys.insert(sale.key);
        index.emplace(sale.key,target.size());
        target.push_back(sale);
        ++touched;
    }
    return touched;
}

struct Result {
    std::vector<Sale> sales;
    std::string error;
    bool unauthorized=false, rate=false, found=false;
    uint64_t retryAfter=0;
};

inline Result fetch(const std::string& essid,const std::string& cf,const std::string& league) {
    Result result;
    using Handle=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
    try {
        struct Apartment {
            Apartment(){winrt::init_apartment();}
            ~Apartment(){winrt::clear_factory_cache();winrt::uninit_apartment();}
        } apartment;
        Handle sess(WinHttpOpen(kv::kUserAgentW.data(),
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
        Handle server(WinHttpConnect(sess.get(),appConfig.historyHost.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
        auto path=appConfig.historyApiPrefix+pricing::encode(league);
        Handle req(WinHttpOpenRequest(server.get(),L"GET",path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
        auto cookie=std::string("POESESSID=")+essid;
        if (!cf.empty()) cookie+="; cf_clearance="+cf;
        auto headers=winrt::to_hstring(L"Accept: application/json\r\nCookie: ")+winrt::to_hstring(cookie)+L"\r\n";
        if (!sess || !server || !req ||
            !WinHttpSetTimeouts(req.get(),appConfig.historyTimeouts[0],appConfig.historyTimeouts[1],appConfig.historyTimeouts[2],appConfig.historyTimeouts[3]) ||
            !WinHttpSendRequest(req.get(),headers.c_str(),-1,nullptr,0,0,0) ||
            !WinHttpReceiveResponse(req.get(),nullptr))
            throw std::runtime_error("Трейд недоступен");
        DWORD code=0,size=sizeof(code);
        WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&size,nullptr);
        if (code==401 || code==403) { result.unauthorized=true; return result; }
        if (code==429) {
            result.rate=true;
            DWORD retry=0;size=sizeof(retry);
            if (WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&retry,&size,nullptr) && retry)
                result.retryAfter=retry;
            return result;
        }
        if (code!=200) throw std::runtime_error("Трейд: HTTP "+std::to_string(code));
        std::string data;
        char buffer[16384];
        DWORD n=0;
        do {
            if (!WinHttpReadData(req.get(),buffer,sizeof(buffer),&n) || data.size()+n>appConfig.maxHistoryReply)
                throw std::runtime_error("Ошибка чтения истории трейда");
            data.append(buffer,n);
        } while (n);
        result.sales=parseHistory(winrt::to_hstring(data));
        result.found=true;
    } catch (const std::runtime_error& e) { result.error=e.what(); }
      catch (...) { result.error="Не удалось прочитать ответ трейда"; }
    return result;
}

inline const Sale* bestFor(const std::vector<Sale>& sales,const roller::Legacy& values,int effect) {
    const auto belt=roller::makeMageblood(values,effect);
    if (!belt) return nullptr;
    const Sale* best=nullptr;
    int bestGap=0;
    for (const auto& sale:sales) {
        const auto sold=sale.mageblood();
        if (!sold || sold->group!=belt->group) continue;
        if (belt->group.duplicates) {
            if (sale.effect<0) continue;
            auto gap=std::abs(sale.effect-effect);
            if (!best || gap<bestGap || (gap==bestGap && sale.time>best->time)) { best=&sale; bestGap=gap; }
        } else if (!best || sale.time>best->time) best=&sale;
    }
    return best;
}
}