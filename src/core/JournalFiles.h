#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace journal {

// Читает файл целиком и требует ровно столько байт, сколько в размере: короткое чтение или
// ошибка — отказ, а не «конец файла». Иначе частичный журнал уходит в parse(), а потом на диск.
inline bool readWholeFile(const std::filesystem::path& path,std::string& out,std::string& error) {
    std::error_code ec;
    const auto size=std::filesystem::file_size(path,ec);
    if (ec) { error="Не удалось определить размер журнала"; return false; }
    std::ifstream in(path,std::ios::binary);
    if (!in) { error="Не удалось открыть журнал"; return false; }
    out.assign(size_t(size),char());
    if (size>0) {
        in.read(out.data(),std::streamsize(size));
        if (in.gcount()!=std::streamsize(size)) { error="Журнал прочитан не полностью"; return false; }
    }
    if (in.bad()) { error="Ошибка чтения журнала"; return false; }
    return true;
}

// Побайтовое сравнение файлов: короткое чтение и ошибки не считаются равенством.
inline bool sameFile(const std::filesystem::path& a,const std::filesystem::path& b) {
    std::error_code ec;
    const auto size=std::filesystem::file_size(a,ec);
    if (ec) return false;
    if (size!=std::filesystem::file_size(b,ec)) return false;
    std::ifstream left(a,std::ios::binary),right(b,std::ios::binary);
    if (!left || !right) return false;
    constexpr std::streamsize step=64*1024;
    std::string blockLeft,blockRight;
    std::streamoff total=0;
    while (total<std::streamoff(size)) {
        const auto want=(std::min)(step,std::streamoff(size)-total);
        blockLeft.assign(size_t(want),char());
        blockRight.assign(size_t(want),char());
        left.read(blockLeft.data(),want);
        right.read(blockRight.data(),want);
        if (left.gcount()!=want || right.gcount()!=want || left.bad() || right.bad()) return false;
        if (std::string_view(blockLeft.data(),size_t(want))!=std::string_view(blockRight.data(),size_t(want))) return false;
        total+=want;
    }
    return true;
}

}  // namespace journal