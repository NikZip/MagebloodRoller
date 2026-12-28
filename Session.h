#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#pragma comment(lib,"crypt32.lib")

namespace session {
inline std::string protect(const std::string& input) {
    DATA_BLOB src{DWORD(input.size()),reinterpret_cast<BYTE*>(const_cast<char*>(input.data()))},dst{};
    if (!CryptProtectData(&src,L"MagebloodRoller session",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&dst))
        throw std::runtime_error("DPAPI: не удалось зашифровать данные");
    std::string out(reinterpret_cast<char*>(dst.pbData),dst.cbData);
    SecureZeroMemory(dst.pbData,dst.cbData);
    LocalFree(dst.pbData);
    return out;
}
inline std::string unprotect(const std::string& input) {
    DATA_BLOB src{DWORD(input.size()),reinterpret_cast<BYTE*>(const_cast<char*>(input.data()))},dst{};
    if (!CryptUnprotectData(&src,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&dst))
        throw std::runtime_error("DPAPI: не удалось расшифровать данные");
    std::string out(reinterpret_cast<char*>(dst.pbData),dst.cbData);
    SecureZeroMemory(dst.pbData,dst.cbData);
    LocalFree(dst.pbData);
    return out;
}
inline bool validCookie(std::string_view s) {
    return s.size()>=16 && s.size()<=4096 && std::ranges::none_of(s,[](unsigned char c){return c<32 || c>126;});
}
inline std::filesystem::path file(const std::filesystem::path& dir) { return dir/L"session.dp"; }
inline void save(const std::filesystem::path& dir,const std::string& cookie) {
    if (!validCookie(cookie)) throw std::runtime_error("Некорректная кука сессии");
    auto target=file(dir);
    std::error_code ec;
    std::filesystem::create_directories(dir,ec);
    auto temp=target;
    temp+=L".tmp";
    auto bytes=protect(cookie);
    std::ofstream out(temp,std::ios::binary|std::ios::trunc);
    out.write(bytes.data(),std::streamsize(bytes.size()));
    out.close();
    if (ec || !out || !MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp,ec);
        throw std::runtime_error("Не удалось записать session.dp");
    }
}
inline std::string load(const std::filesystem::path& dir) {
    auto target=file(dir);
    std::error_code ec;
    if (!std::filesystem::exists(target,ec)) {
        if (ec) throw std::runtime_error("Недоступен session.dp");
        return {};
    }
    auto size=std::filesystem::file_size(target,ec);
    if (ec || size==0 || size>65536) throw std::runtime_error("Повреждён session.dp");
    std::ifstream in(target,std::ios::binary);
    std::string data(size,'\0');
    if (!in.read(data.data(),std::streamsize(size))) throw std::runtime_error("Не читается session.dp");
    auto cookie=unprotect(data);
    if (!validCookie(cookie)) throw std::runtime_error("Повреждён session.dp");
    return cookie;
}
inline void remove(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove(file(dir),ec);
}
}