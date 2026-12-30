#pragma once
// Разбор и запись журнала правил. Чистые функции: файловый ввод-вывод остаётся в плагине.
#include "core/Roll.h"
#include <charconv>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

inline std::vector<std::string> splitTabs(const std::string& line) {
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
inline bool parseInteger(const std::string& text,int& value) {
    if (text.empty()) return false;
    int parsed=0;
    auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),parsed);
    if (ec!=std::errc{} || end!=text.data()+text.size() || parsed<0 || parsed>65535) return false;
    value=parsed;
    return true;
}
// Отдельно от parseInteger: тот режет всё выше 65535, а метка времени хранит unix-секунды.
inline bool parseStamp(const std::string& text,unsigned& value) {
    if (text.empty()) return false;
    unsigned parsed=0;
    auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),parsed);
    if (ec!=std::errc{} || end!=text.data()+text.size()) return false;
    value=parsed;
    return true;
}
inline bool parseIdList(const std::string& text,std::vector<int>& ids) {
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

namespace journal {

// v1 читается для миграции, пишется всегда v3.
inline constexpr std::string_view headerV1="MagebloodRoller journal 1";
inline constexpr std::string_view headerV2="MagebloodRoller journal 2";
inline constexpr std::string_view headerV3="MagebloodRoller journal 3";

struct LoadResult {
    roller::Rules rules;
    bool legacy=false;   // файл в формате v1: плагину нужно переписать его в v3 с резервной копией
    bool v3=false;       // файл уже v3: переписывать нечего
};

inline void appendIds(std::string& out,const int* ids,int count) {
    out+='\t';
    for (int i=0;i<count;++i) { if (i) out+=','; out+=std::to_string(ids[i]); }
}

inline std::string serialize(const roller::Rules& rules) {
    std::string out{std::string(headerV3)+"\n"};
    out+="excluded";
    appendIds(out,rules.excluded.data(),int(rules.excluded.size()));
    out+='\n';
    // порядок списка сохраняется: правило пишется строкой rule с флагами exact и noDup
    for (const auto& rule:rules.rules) {
        out+="rule";
        appendIds(out,rule.ids.data(),rule.size);
        out+="	"+std::to_string(rule.through);
        out+='\t';
        out+=rule.exact?"1":"0";
        out+='\t';
        out+=rule.noDup?"1":"0";
        out+='\t'+std::to_string(rule.changed);
        out+='\n';
    }
    return out;
}

inline std::vector<std::string_view> splitLines(std::string_view text) {
    std::vector<std::string_view> out;
    size_t start=0;
    while (true) {
        auto pos=text.find('\n',start);
        auto end=pos==std::string_view::npos?text.size():pos;
        auto line=text.substr(start,end-start);
        if (!line.empty() && line.back()=='\r') line.remove_suffix(1);
        out.push_back(line);
        if (pos==std::string_view::npos) break;
        start=pos+1;
    }
    return out;
}

inline bool parse(std::string_view text, LoadResult& out, std::string& error) {
    const auto all=splitLines(text);
    if (all.empty()) { error="журнал пуст"; return false; }
    const bool v1=all.front()==headerV1;
    const bool v2=all.front()==headerV2;
    const bool v3=all.front()==headerV3;
    if (!v1 && !v2 && !v3) { error="заголовок журнала не совпал"; return false; }
    bool haveExcluded=false;
    roller::Rules loaded;
    for (size_t i=1;i<all.size();++i) {
        if (all[i].empty()) continue;
        const std::string line(all[i]);
        auto parts=splitTabs(line);
        if (parts.empty()) continue;
        int through=50;
        if (v1 && (parts[0]=="group" || parts[0]=="combo") && (parts.size()==3 || (parts[0]=="combo" && parts.size()==4)) &&
            (!parseInteger(parts[2],through) || through<kv::kEffectMin || through>kv::kEffectMax)) { error="порог вне 25-50"; return false; }
        if (parts[0]=="excluded") {
            std::vector<int> ids;
            if (haveExcluded || parts.size()!=2 || !parseIdList(parts[1],ids)) { error="строка excluded некорректна"; return false; }
            haveExcluded=true;
            std::sort(ids.begin(),ids.end());
            ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
            loaded.excluded=std::move(ids);
        } else if (v1 && parts[0]=="group") {
            std::vector<int> ids;
            if ((parts.size()!=2 && parts.size()!=3) || !parseIdList(parts[1],ids) || ids.empty() || ids.size()>4) { error="состав группы некорректен"; return false; }
            std::sort(ids.begin(),ids.end());
            if (std::adjacent_find(ids.begin(),ids.end())!=ids.end()) { error="в составе группы есть повторы"; return false; }
            if (!loaded.addRule(ids,through,true,false)) { error="группа не добавлена"; return false; }
        } else if (v1 && parts[0]=="combo") {
            std::vector<int> ids;
            if (parts.size()<2 || parts.size()>4 || !parseIdList(parts[1],ids)) { error="состав сочетания некорректен"; return false; }
            bool dupFlag=false;
            if (parts.size()==4) { int flag=0; if (!parseInteger(parts[3],flag) || (flag!=0 && flag!=1)) { error="флаг дублей некорректен"; return false; } dupFlag=flag==1; }
            if (!loaded.addRule(ids,through,false,dupFlag)) { error="сочетание не добавлено"; return false; }
        } else if ((v2 || v3) && parts[0]=="rule") {
            // v2-строка из пяти полей читается как v3 с нулевым changed
            if (parts.size()!=5 && parts.size()!=6) { error="строка правила некорректна"; return false; }
            std::vector<int> ids;
            if (!parseIdList(parts[1],ids) || ids.empty() || ids.size()>4) { error="состав правила некорректен"; return false; }
            int exact=0,noDup=0;
            if (!parseInteger(parts[3],exact) || (exact!=0 && exact!=1)) { error="флаг точности некорректен"; return false; }
            if (!parseInteger(parts[4],noDup) || (noDup!=0 && noDup!=1)) { error="флаг дублей некорректен"; return false; }
            if (!parseInteger(parts[2],through) || through<kv::kEffectMin || through>kv::kEffectMax) { error="порог вне 25-50"; return false; }
            unsigned stamp=0;
            if (parts.size()==6 && (!parseStamp(parts[5],stamp) || stamp>4294967295u)) { error="метка изменения некорректна"; return false; }
            std::sort(ids.begin(),ids.end());
            // повтор id в точном правиле — повреждение журнала, а не нормализация
            if (exact && std::adjacent_find(ids.begin(),ids.end())!=ids.end()) { error="в точном правиле есть повторы id"; return false; }
            if (!loaded.addRule(ids,through,exact!=0,noDup!=0)) { error="правило не добавлено"; return false; }
            loaded.rules.back().changed=stamp;
        } else if (v1) {
            continue;   // v1 исторически пропускала неизвестные типы строк
        } else {
            error="неизвестная строка журнала"; return false;
        }
    }
    if (!haveExcluded) { error="в журнале нет строки excluded"; return false; }
    out.rules=std::move(loaded);
    out.legacy=v1;
    out.v3=v3;
    return true;
}

}  // namespace journal