#pragma once
// Разбор и запись журнала правил. Чистые функции: файловый ввод-вывод остаётся в плагине.
#include "Roll.h"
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

inline constexpr std::string_view header="MagebloodRoller journal 1";

inline void appendIds(std::string& out,const int* ids,int count) {
    out+='\t';
    for (int i=0;i<count;++i) { if (i) out+=','; out+=std::to_string(ids[i]); }
}

inline std::string serialize(const roller::Rules& rules) {
    std::string out{std::string(header)+"\n"};
    out+="excluded";
    appendIds(out,rules.excluded.data(),int(rules.excluded.size()));
    out+='\n';
    for (const auto& group:rules.groups) {
        out+="group";
        appendIds(out,group.ids.data(),4-group.duplicates);
        if (group.through!=50) out+='\t'+std::to_string(group.through);
        out+='\n';
    }
    for (const auto& combo:rules.combinations) {
        out+="combo";
        appendIds(out,combo.ids.data(),combo.size);
        if (combo.noDup) out+='\t'+std::to_string(combo.through)+"\t1";
        else if (combo.through!=50) out+='\t'+std::to_string(combo.through);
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

inline bool parse(std::string_view text,roller::Rules& out,std::string& error) {
    const auto all=splitLines(text);
    if (all.empty() || all.front()!=header) { error="заголовок журнала не совпал"; return false; }
    bool haveExcluded=false;
    roller::Rules loaded;
    for (size_t i=1;i<all.size();++i) {
        if (all[i].empty()) continue;
        const std::string line(all[i]);
        auto parts=splitTabs(line);
        if (parts.empty()) continue;
        int through=50;
        if ((parts[0]=="group" || parts[0]=="combo") && (parts.size()==3 || (parts[0]=="combo" && parts.size()==4)) &&
            (!parseInteger(parts[2],through) || through<25 || through>50)) { error="порог вне 25-50"; return false; }
        if (parts[0]=="excluded") {
            std::vector<int> ids;
            if (haveExcluded || parts.size()!=2 || !parseIdList(parts[1],ids)) { error="строка excluded некорректна"; return false; }
            haveExcluded=true;
            std::sort(ids.begin(),ids.end());
            ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
            loaded.excluded=std::move(ids);
        } else if (parts[0]=="group") {
            std::vector<int> ids;
            if ((parts.size()!=2 && parts.size()!=3) || !parseIdList(parts[1],ids) || ids.empty() || ids.size()>4) { error="состав группы некорректен"; return false; }
            std::sort(ids.begin(),ids.end());
            if (std::adjacent_find(ids.begin(),ids.end())!=ids.end()) { error="в составе группы есть повторы"; return false; }
            roller::Legacy values{};
            values.fill(ids.front());
            std::copy(ids.begin(),ids.end(),values.begin());
            if (!loaded.excludeGroup(values,through)) { error="группа не добавлена"; return false; }
        } else if (parts[0]=="combo") {
            std::vector<int> ids;
            if (parts.size()<2 || parts.size()>4 || !parseIdList(parts[1],ids)) { error="состав сочетания некорректен"; return false; }
            bool dupFlag=false;
            if (parts.size()==4) { int flag=0; if (!parseInteger(parts[3],flag) || (flag!=0 && flag!=1)) { error="флаг дублей некорректен"; return false; } dupFlag=flag==1; }
            if (!loaded.addCombination(ids,through,dupFlag)) { error="сочетание не добавлено"; return false; }
        }
    }
    if (!haveExcluded) { error="в журнале нет строки excluded"; return false; }
    out=std::move(loaded);
    return true;
}

}  // namespace journal