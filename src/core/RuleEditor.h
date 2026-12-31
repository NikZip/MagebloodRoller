#pragma once
#include "core/Roll.h"

namespace roller {
class RuleEditor {
public:
    enum class Mode { Exact, Duplicate };
    int through=30;

    static bool isExcluded(const Rules& rules,int id) {
        return rules.isExcluded(id);
    }
    static bool setExcluded(Rules& rules,int id,bool checked) {
        if (rules.isExcluded(id)==checked) return false;
        rules.toggle(id);
        return true;
    }
    bool picked(int id) const {
        return std::find(ids.begin(),ids.end(),id)!=ids.end();
    }
    bool canToggle(int id) const {
        return !nameOf(id).empty() && (ids.size()<4 || picked(id));
    }
    void toggle(int id) {
        if (!canToggle(id)) return;
        auto it=std::find(ids.begin(),ids.end(),id);
        if (it!=ids.end()) ids.erase(it);
        else {
            ids.push_back(id);
            std::sort(ids.begin(),ids.end());
        }
    }
    bool available(Mode mode) const {
        return ids.size()>=2 && (mode==Mode::Exact || ids.size()<4);
    }
    std::optional<Mode> active() const {
        if (!available(Mode::Exact)) return std::nullopt;
        return available(preferred)?preferred:Mode::Exact;
    }
    void select(Mode mode) {
        if (available(mode)) preferred=mode;
    }
    Rule draft() const {
        Rule rule;
        rule.size=int(ids.size());
        std::copy(ids.begin(),ids.end(),rule.ids.begin());
        rule.through=through;
        rule.exact=ids.size()==4;
        rule.noDup=!rule.exact && active()==Mode::Exact;
        return rule;
    }
    static bool preview(const Legacy& values,const Rule& rule) {
        static const Rules probe;
        return probe.matches(values,rule);
    }
    bool add(Rules& rules,unsigned stamp) {
        const auto rule=draft();
        if (!rule.valid() || !rules.addRule(ids,rule.through,rule.exact,rule.noDup)) return false;
        rules.rules.back().changed=stamp;
        ids.clear();
        preferred=Mode::Exact;
        return true;
    }
private:
    std::vector<int> ids;
    Mode preferred=Mode::Exact;
};
}
