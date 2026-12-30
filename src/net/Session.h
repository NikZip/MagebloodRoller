#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/Constants.h"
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
    return s.size()>=appConfig.cookieMinLen && s.size()<=appConfig.cookieMaxLen && std::ranges::none_of(s,[](unsigned char c){return c<32 || c>126;});
}
inline std::filesystem::path file(const std::filesystem::path& dir) { return dir/L"session.dp"; }
inline std::filesystem::path cfFile(const std::filesystem::path& dir) { return dir/L"cfclearance.dp"; }
inline void writeProtected(const std::filesystem::path& target,const std::string& cookie) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(),ec);
    auto temp=target;
    temp+=L".tmp";
    auto bytes=protect(cookie);
    std::ofstream out(temp,std::ios::binary|std::ios::trunc);
    out.write(bytes.data(),std::streamsize(bytes.size()));
    out.close();
    if (ec || !out || !MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp,ec);
        throw std::runtime_error("Не удалось записать "+target.filename().string());
    }
}
inline std::string readProtected(const std::filesystem::path& target) {
    std::error_code ec;
    if (!std::filesystem::exists(target,ec)) {
        if (ec) throw std::runtime_error("Недоступен "+target.filename().string());
        return {};
    }
    auto size=std::filesystem::file_size(target,ec);
    if (ec || size==0 || size>appConfig.maxCredFile) throw std::runtime_error("Повреждён "+target.filename().string());
    std::ifstream in(target,std::ios::binary);
    std::string data(size,'\0');
    if (!in.read(data.data(),std::streamsize(size))) throw std::runtime_error("Не читается "+target.filename().string());
    auto cookie=unprotect(data);
    if (!validCookie(cookie)) throw std::runtime_error("Повреждён "+target.filename().string());
    return cookie;
}
inline void save(const std::filesystem::path& dir,const std::string& cookie) {
    if (!validCookie(cookie)) throw std::runtime_error("Некорректная кука сессии");
    writeProtected(file(dir),cookie);
}
inline std::string load(const std::filesystem::path& dir) { return readProtected(file(dir)); }
inline std::string loadCf(const std::filesystem::path& dir) { return readProtected(cfFile(dir)); }
inline void saveCf(const std::filesystem::path& dir,const std::string& cookie) {
    if (cookie.empty()) {
        std::error_code ec;
        std::filesystem::remove(cfFile(dir),ec);
        return;
    }
    if (!validCookie(cookie)) throw std::runtime_error("Некорректный cf_clearance");
    writeProtected(cfFile(dir),cookie);
}
inline void savePair(const std::filesystem::path& dir,const std::string& essid,const std::string& cf) {
    save(dir,essid);
    saveCf(dir,cf);
}
// Старый формат — одна строка «POESESSID=...; cf_clearance=...» в session.dp; разбираем на части
inline void loadPair(const std::filesystem::path& dir,std::string& essid,std::string& cf) {
    essid=load(dir);
    cf=loadCf(dir);
    if (!cf.empty() || essid.empty()) return;
    const std::string marker="cf_clearance=";
    auto pos=essid.find(marker);
    if (pos==std::string::npos) return;
    auto trim=[](std::string s) {
        while (!s.empty() && (s.back()==';'||s.back()==' '||s.back()=='\t')) s.pop_back();
        size_t start=0;
        while (start<s.size() && (s[start]==' '||s[start]=='\t')) ++start;
        return s.substr(start);
    };
    auto head=trim(essid.substr(0,pos));
    cf=trim(essid.substr(pos+marker.size()));
    if (head.rfind("POESESSID=",0)==0) head=trim(head.substr(10));
    if (!head.empty()) essid=head;
}
inline void remove(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove(file(dir),ec);
    std::filesystem::remove(cfFile(dir),ec);
}
}