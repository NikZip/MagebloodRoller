#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/Constants.h"
#include "net/Trade.h"
#include "net/TradeHistory.h"
#include "net/Session.h"
#include <cstdio>
#include <map>
#include <optional>
#include <set>

namespace salesync {
using Json=pricing::Json;
using Array=pricing::Array;
using Value=winrt::Windows::Data::Json::JsonValue;
// Хост и пути узлов — в appConfig (FirebaseHost, FirebaseSalesPath, FirebasePricesPath,
// FirebaseUsersPath); секция [Consts] roller.ini.

inline std::string saleId(const std::string& key) {
    std::string out;
    out.reserve(key.size());
    for (char c:key) out+=(c=='.'||c=='#'||c=='$'||c=='/'||c=='['||c==']')?'_':c;
    return out;
}

// Очистка может сплющить разные продажи ("a.b" и "a_b"); внутри одного PATCH
// добавляем суффикс, чтобы одна не перезаписала другую. Полный ключ хранится
// в самой записи, поэтому суффиксованные имена при чтении распознаются.
inline std::string uniqueSaleId(const std::string& key,std::set<std::string>& used) {
    std::string name=saleId(key);
    for (int n=2; !used.insert(name).second; ++n) name=saleId(key)+"_"+std::to_string(n);
    return name;
}

inline Json serialize(const history::Sale& sale) {
    Json json;
    history::put(json,L"key",sale.key);
    history::put(json,L"time",sale.time);
    history::put(json,L"league",sale.league);
    history::put(json,L"effect",sale.effect);
    history::put(json,L"charms",sale.charms);
    json.SetNamedValue(L"amount",Value::CreateNumberValue(sale.amount));
    history::put(json,L"currency",sale.currency);
    json.SetNamedValue(L"base",Value::CreateNumberValue(sale.base));
    json.SetNamedValue(L"hasLegacy",Value::CreateBooleanValue(sale.hasLegacy));
    Array legacy;
    for (int id:sale.legacy) legacy.Append(Value::CreateNumberValue(id));
    json.SetNamedValue(L"legacy",legacy);
    if (!sale.owner.empty()) history::put(json,L"owner",sale.owner);
    return json;
}

inline std::optional<history::Sale> deserialize(const Json& json) {
    history::Sale sale;
    sale.key=winrt::to_string(json.GetNamedString(L"key",L""));
    sale.time=winrt::to_string(json.GetNamedString(L"time",L""));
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
    if (sale.key.empty() || sale.time.empty() || sale.time.size()>40 || legacy.Size()!=4 ||
        !(sale.amount>0 && sale.amount<=appConfig.maxAmount) || sale.currency.size()>64 ||
        sale.owner.size()>128) return std::nullopt;
    for (unsigned i=0;i<4;++i) {
        double v=legacy.GetNumberAt(i);
        if (!(v>=-1 && v<=65535 && v==std::floor(v))) return std::nullopt;
        sale.legacy[i]=int(v);
    }
    return sale;
}

struct Account {
    std::string key,uid,refresh,token;
    uint64_t expires=0;
};

inline std::filesystem::path credFile(const std::filesystem::path& dir) { return dir/L"firebase.dp"; }

inline void saveAccount(const std::filesystem::path& dir,const Account& account) {
    std::error_code ec;
    auto target=credFile(dir);
    if (account.uid.empty()) {
        std::filesystem::remove(target,ec);
        // провал удаления не молчим: иначе при следующем запуске аккаунт вернётся из файла
        if (ec) throw std::runtime_error("Не удалось удалить firebase.dp: "+ec.message());
        return;
    }
    std::filesystem::create_directories(dir,ec);
    auto temp=target;
    temp+=L".tmp";
    auto bytes=session::protect(account.key+"\n"+account.uid+"\n"+account.refresh);
    std::ofstream out(temp,std::ios::binary|std::ios::trunc);
    out.write(bytes.data(),std::streamsize(bytes.size()));
    out.close();
    if (ec || !out || !MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp,ec);
        throw std::runtime_error("Не удалось записать firebase.dp");
    }
}

inline Account loadAccount(const std::filesystem::path& dir) {
    auto target=credFile(dir);
    std::error_code ec;
    if (!std::filesystem::exists(target,ec)) {
        if (ec) throw std::runtime_error("Недоступен firebase.dp");
        return {};
    }
    auto size=std::filesystem::file_size(target,ec);
    if (ec || size==0 || size>appConfig.maxCredFile) throw std::runtime_error("Повреждён firebase.dp");
    std::ifstream in(target,std::ios::binary);
    std::string data(size,'\0');
    if (!in.read(data.data(),std::streamsize(size))) throw std::runtime_error("Не читается firebase.dp");
    Account account;
    std::istringstream input(session::unprotect(data));
    if (!std::getline(input,account.key) || !std::getline(input,account.uid) || !std::getline(input,account.refresh) ||
        account.key.empty() || account.key.size()>160 || account.uid.empty() || account.uid.size()>128 ||
        account.refresh.empty() || account.refresh.size()>16384) throw std::runtime_error("Повреждён firebase.dp");
    return account;
}

struct HttpError: std::runtime_error {
    int status;
    bool unauthorized;
    HttpError(int code,const std::string& message)
        :std::runtime_error(message),status(code),unauthorized(code==401 || code==403) {}
};

struct Response { int status=0; std::string body; };

inline Response request(const wchar_t* target,const wchar_t* method,const std::wstring& path,
                        const std::string& body,const wchar_t* headers) {
    using Handle=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
    Handle sess(WinHttpOpen(kv::kUserAgentW.data(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
    Handle server(WinHttpConnect(sess.get(),target,INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
    Handle req(WinHttpOpenRequest(server.get(),method,path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
    if (!sess || !server || !req ||
        !WinHttpSetTimeouts(req.get(),appConfig.firebaseTimeouts[0],appConfig.firebaseTimeouts[1],appConfig.firebaseTimeouts[2],appConfig.firebaseTimeouts[3]) ||
        !WinHttpSendRequest(req.get(),headers,-1,body.empty()?nullptr:static_cast<void*>(const_cast<char*>(body.data())),
            DWORD(body.size()),DWORD(body.size()),0) ||
        !WinHttpReceiveResponse(req.get(),nullptr))
        throw std::runtime_error("Firebase недоступен. Проверьте сеть");
    DWORD status=0,size=sizeof(status);
    WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr);
    Response response{int(status),{}};
    char chunk[8192];
    DWORD n=0;
    do {
        if (!WinHttpReadData(req.get(),chunk,sizeof(chunk),&n) || response.body.size()+n>appConfig.maxFirebaseReply)
            throw std::runtime_error("Firebase: слишком большой ответ");
        response.body.append(chunk,n);
    } while (n);
    if (status!=200 && status!=204)
        throw HttpError(int(status),"Firebase отклонил запрос: HTTP "+std::to_string(status));
    return response;
}

inline std::string form(const std::string& value) {
    auto encoded=pricing::encode(value);
    return winrt::to_string(encoded);
}

inline Json parse(const std::string& body) {
    return Json::Parse(winrt::to_hstring(body));
}

// Firebase отдаёт expiresIn/expires_in то строкой ("3600"), то числом — читаем терпимо
inline double expiresInOf(const Json& json,const wchar_t* key) {
    try {
        auto text=winrt::to_string(json.GetNamedString(key,L""));
        if (!text.empty()) {
            try { return std::stod(text); } catch (...) {}
        }
    } catch (const winrt::hresult_error&) {}
    try { return json.GetNamedNumber(key,appConfig.tokenFallbackSec); } catch (const winrt::hresult_error&) {}
    return appConfig.tokenFallbackSec;
}

inline Account authenticate(const Account& account,const std::string& email,const std::string& password) {
    auto result=account;
    if (email.empty()) {
        if (!result.token.empty() && GetTickCount64()<result.expires) return result;
        if (result.key.empty() || result.refresh.empty()) throw std::runtime_error("Firebase: нет сохранённого доступа");
        std::string body="grant_type=refresh_token&refresh_token="+form(result.refresh);
        auto json=parse(request(appConfig.firebaseAuthHost.c_str(),L"POST",L"/v1/token?key="+pricing::encode(result.key),
            body,L"Content-Type: application/x-www-form-urlencoded\r\n").body);
        if (winrt::to_string(json.GetNamedString(L"user_id",L""))!=result.uid)
            throw std::runtime_error("Firebase: ответ не совпал с учётной записью");
        result.token=winrt::to_string(json.GetNamedString(L"id_token",L""));
        result.refresh=winrt::to_string(json.GetNamedString(L"refresh_token",winrt::to_hstring(result.refresh)));
        result.expires=GetTickCount64()+(std::max)(int(expiresInOf(json,L"expires_in"))-int(appConfig.tokenMarginSec),int(appConfig.tokenMinSec))*1000;
    } else {
        if (result.key.empty() || email.empty() || password.empty())
            throw std::runtime_error("Укажите Web API key, email и пароль");
        Json payload;
        payload.SetNamedValue(L"email",Value::CreateStringValue(winrt::to_hstring(email)));
        payload.SetNamedValue(L"password",Value::CreateStringValue(winrt::to_hstring(password)));
        payload.SetNamedValue(L"returnSecureToken",Value::CreateBooleanValue(true));
        auto json=parse(request(appConfig.firebaseIdentityHost.c_str(),L"POST",
            L"/v1/accounts:signInWithPassword?key="+pricing::encode(result.key),
            winrt::to_string(payload.Stringify()),L"Content-Type: application/json\r\n").body);
        result.uid=winrt::to_string(json.GetNamedString(L"localId",L""));
        result.token=winrt::to_string(json.GetNamedString(L"idToken",L""));
        result.refresh=winrt::to_string(json.GetNamedString(L"refreshToken",L""));
        result.expires=GetTickCount64()+(std::max)(int(expiresInOf(json,L"expiresIn"))-int(appConfig.tokenMarginSec),int(appConfig.tokenMinSec))*1000;
    }
    if (result.uid.empty() || result.token.empty() || result.refresh.empty())
        throw std::runtime_error("Firebase: неполный ответ входа");
    return result;
}

inline std::string isoNow() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    wchar_t buf[32];
    swprintf(buf,32,L"%04d-%02d-%02dT%02d:%02d:%02dZ",st.wYear,st.wMonth,st.wDay,st.wHour,st.wMinute,st.wSecond);
    return winrt::to_string(buf);
}

struct Result {
    Account account;
    std::vector<history::Sale> remote;
    std::map<std::string,double> prices;
    std::map<std::string,std::string> nicks;   // uid → ник; при неудаче остаётся пустым
    int patched=0;
    std::string error;
    bool unauthorized=false,authenticated=false;
    std::string acknowledged;
    void fail(const std::string& message) {
        if (!error.empty()) error+="; ";
        error+=message;
    }
};

struct Sample { std::string time; double value=0; };

struct PriceQueue {
    Sample pending;
    bool ready=false;
    void offer(Sample sample) { pending=std::move(sample); ready=true; }
    Sample take() { ready=false; return pending; }
    void ack(const std::string& time) { if (time==pending.time) pending={}; }
};

template<class Send>
void syncData(Result& result,const std::vector<history::Sale>& local,const Sample& sample,Send send);

inline Result sync(Account account,const std::string& email,const std::string& password,
                   const std::vector<history::Sale>& local,Sample sample) {
    Result result;
    struct Apartment {
        Apartment(){winrt::init_apartment();}
        ~Apartment(){winrt::clear_factory_cache();winrt::uninit_apartment();}
    } apartment;
    try {
        account=authenticate(account,email,password);
        result.account=account;
    } catch (const HttpError& e) { result.error=e.what(); result.unauthorized=e.unauthorized; return result; }
      catch (const std::runtime_error& e) { result.error=e.what(); return result; }
      catch (const winrt::hresult_error& e) { result.error="Firebase: вход — "+winrt::to_string(e.message()); return result; }
      catch (...) { result.error="Не удалось обработать вход Firebase"; return result; }
    result.authenticated=true;
    syncData(result,local,sample,request);
    return result;
}

template<class Send>
void syncData(Result& result,const std::vector<history::Sale>& local,const Sample& sample,Send send) {
    const auto& account=result.account;
    const auto auth=L".json?auth="+pricing::encode(account.token);
    auto attempt=[&](std::string stage,auto action) {
        try { action(); return true; }
        catch (const HttpError& e) { result.unauthorized|=e.unauthorized; result.fail(stage+e.what()); }
        catch (const winrt::hresult_error& e) { result.fail(stage+winrt::to_string(e.message())); }
        catch (const std::exception& e) { result.fail(stage+e.what()); }
        catch (...) { result.fail(stage+"ошибка данных"); }
        return false;
    };
    auto read=[&](const std::wstring& path) {
        auto body=send(appConfig.firebaseHost.c_str(),L"GET",path+auth,{},L"Accept: application/json\r\n").body;
        return body=="null" || body=="\"\"" ? Json{} : parse(body);
    };
    attempt("Продажи: ",[&] {
        auto remote=read(appConfig.firebaseSalesPath);
        std::set<std::string> seen;

        for (const auto& user:remote) {
            if (user.Value().ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) continue;
            for (const auto& row:user.Value().GetObject()) {
                if (row.Value().ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object) continue;
                if (auto sale=deserialize(row.Value().GetObject())) {
                    // владелец берётся из ключа пользователя: в самой записи его может не быть.
                    // Ключ проверяем до подстановки, иначе ветка с испорченным именем обошла бы лимит.
                    const std::string uid=winrt::to_string(user.Key());
                    if (!uid.empty() && uid.size()<=128) sale->owner=uid;
                    if (seen.insert(sale->key).second) result.remote.push_back(std::move(*sale));
                }
            }
        }
        Json patch;
        std::set<std::string> used;
        for (const auto& sale:local)
            // чужую продажу под своим uid не выгружаем: локальный список хранит всю историю группы,
            // и пропавшая на сервере чужая запись иначе вернулась бы с нашим владельцем
            if (!seen.count(sale.key) && (sale.owner.empty() || sale.owner==account.uid)) {
                auto signed_=sale;
                if (signed_.owner.empty()) signed_.owner=account.uid;
                patch.SetNamedValue(winrt::to_hstring(uniqueSaleId(sale.key,used)),salesync::serialize(signed_));
            }
        if (patch.Size()) {
            send(appConfig.firebaseHost.c_str(),L"PATCH",appConfig.firebaseSalesPath+L"/"+pricing::encode(account.uid)+auth+L"&print=silent",
                winrt::to_string(patch.Stringify()),L"Content-Type: application/json\r\n");
            result.patched=int(patch.Size());
        }
    });
    using Type=winrt::Windows::Data::Json::JsonValueType;
    attempt("Ники: ",[&] {
        for (const auto& user:read(appConfig.firebaseUsersPath)) {
            if (user.Value().ValueType()!=Type::Object) continue;
            const auto nick=winrt::to_string(user.Value().GetObject().GetNamedString(L"nick",L""));
            if (!nick.empty() && nick.size()<=64) result.nicks.emplace(winrt::to_string(user.Key()),nick);
        }
    });
    if (!attempt("Чтение цен: ",[&] {
        for (const auto& row:read(appConfig.firebasePricesPath)) {
            if (row.Value().ValueType()!=Type::Number) continue;
            const double price=row.Value().GetNumber();
            const auto time=winrt::to_string(row.Key());
            if (time.size()==20 && time[10]=='T' && time.back()=='Z' && price>0 && price<appConfig.maxPrice)
                result.prices[time]=price;
        }
    })) return;
    if (sample.time.empty() || !(sample.value>0 && sample.value<appConfig.maxPrice)) return;
    attempt("Запись цены: ",[&] {
        const auto next=result.prices.upper_bound(sample.time);
        if (next==result.prices.begin() || (std::prev(next)->first!=sample.time && std::prev(next)->second!=sample.value)) {
            Json patch;
            patch.SetNamedValue(winrt::to_hstring(sample.time),Value::CreateNumberValue(sample.value));
            send(appConfig.firebaseHost.c_str(),L"PATCH",appConfig.firebasePricesPath+auth+L"&print=silent",
                winrt::to_string(patch.Stringify()),L"Content-Type: application/json\r\n");
            result.prices[sample.time]=sample.value;
        }
        result.acknowledged=sample.time;
    });
}
}