#pragma once
#include "core/Constants.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <ctime>

namespace pricing {
struct Budget {
    // Окна «секунды → максимум запросов» берутся из appConfig.budgetWindows (дефолт kv::kBudgetWindows).
    static uint64_t now(){return uint64_t(std::time(nullptr));}
    std::string key;
    std::vector<uint64_t> times;
    uint64_t pause=0;
    static unsigned longestWindow() {
        unsigned longest=0;
        for (auto [seconds,cap]:appConfig.budgetWindows) if (seconds>longest) longest=seconds;
        return longest;
    }
    static unsigned largestCap() {
        unsigned cap=0;
        for (auto [seconds,cap0]:appConfig.budgetWindows) if (cap0>cap) cap=cap0;
        return cap;
    }
    unsigned used(uint64_t t,unsigned seconds) const {
        return unsigned(std::ranges::count_if(times,[=](auto stamp){return stamp+seconds>t;}));
    }
    uint64_t until(uint64_t t) const {
        auto end=pause;
        for (auto [seconds,cap]:appConfig.budgetWindows) if (times.size()>=cap)
            end=(std::max)(end,times[times.size()-cap]+seconds+1);
        return end>t?end:0;
    }
    void reserve() {
        auto t=now();
        std::erase_if(times,[=](auto stamp){return stamp+longestWindow()<=t;});
        times.push_back(t);
    }
};
struct BudgetStore {
    std::filesystem::path file;
    std::vector<Budget> budgets;
    bool writeFailed=false;
    Budget& get(const std::string& key) {
        for (auto& b:budgets) if (b.key==key) return b;
        budgets.push_back(Budget{});
        budgets.back().key=key;
        return budgets.back();
    }
    const Budget* find(const std::string& key) const {
        for (auto& b:budgets) if (b.key==key) return &b;
        return nullptr;
    }
    void load(const std::filesystem::path& path) {
        file=path; budgets.clear();
        std::ifstream in(file);
        if (!in) return;
        auto t=Budget::now();
        std::string line;
        if (!std::getline(in,line)||line.empty()) return;
        auto parse=[&](const std::string& s){
            auto tab=s.find('\t');
            if (tab==std::string::npos) return;
            Budget& b=get(s.substr(0,tab));
            std::istringstream ss(s.substr(tab+1));
            uint64_t stamp;
            if (!(ss>>stamp)) return;
            b.pause=stamp<=t+86400?stamp:0;
            while (b.times.size()<Budget::largestCap() && ss>>stamp) if (stamp<=t && stamp+Budget::longestWindow()>t) b.times.push_back(stamp);
            std::ranges::sort(b.times);
        };
        if (line.find('\t')==std::string::npos) {
            Budget& b=get("");
            uint64_t stamp;
            std::istringstream first(line);
            if (!(first>>stamp)) return;
            b.pause=stamp<=t+86400?stamp:0;
            while (b.times.size()<Budget::largestCap() && in>>stamp) if (stamp<=t && stamp+Budget::longestWindow()>t) b.times.push_back(stamp);
            std::ranges::sort(b.times);
            return;
        }
        parse(line);
        while (std::getline(in,line)) if (!line.empty()) parse(line);
    }
    void save() {
        if (file.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(),ec);
        auto tmp=file; tmp+=L".tmp";
        bool ok=true;
        {
            std::ofstream out(tmp,std::ios::trunc);
            for (auto& b:budgets) {
                out<<b.key<<'\t'<<b.pause;
                for (auto stamp:b.times) out<<' '<<stamp;
                out<<'\n';
                if (!out) ok=false;
            }
        }
        writeFailed=!ok || !MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING);
    }
};
}
