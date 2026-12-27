#pragma once
#include <filesystem>
#include <fstream>
#include <ctime>

namespace pricing {
struct Budget {
    static constexpr std::pair<unsigned,unsigned> windows[]={{10,3},{60,10},{300,20},{21600,450}};
    static uint64_t now(){return uint64_t(std::time(nullptr));}
    std::filesystem::path file;
    std::vector<uint64_t> times;
    uint64_t pause=0;
    bool writeFailed=false;
    unsigned used(uint64_t t,unsigned seconds) const {
        return unsigned(std::ranges::count_if(times,[=](auto stamp){return stamp+seconds>t;}));
    }
    uint64_t until(uint64_t t) const {
        auto end=pause;
        for (auto [seconds,cap]:windows) if (times.size()>=cap)
            end=(std::max)(end,times[times.size()-cap]+seconds+1);
        return end>t?end:0;
    }
    void load(const std::filesystem::path& path) {
        file=path;
        std::ifstream in(file);
        auto t=now();uint64_t stamp;
        if (!(in>>stamp)) return;
        pause=stamp<=t+86400?stamp:0;
        times.clear();
        while (times.size()<450 && in>>stamp) if (stamp<=t && stamp+21600>t) times.push_back(stamp);
        std::ranges::sort(times);
    }
    void save() {
        if (file.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(),ec);
        auto tmp=file;tmp+=L".tmp";
        std::ofstream out(tmp,std::ios::trunc);
        out<<pause<<'\n';for (auto stamp:times) out<<stamp<<'\n';
        out.close();
        writeFailed=!out || !MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING);
    }
    void reserve() {
        auto t=now();
        std::erase_if(times,[=](auto stamp){return stamp+21600<=t;});
        times.push_back(t);
    }
};
}
