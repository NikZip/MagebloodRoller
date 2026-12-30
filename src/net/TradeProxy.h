#pragma once
#include "core/Constants.h"
#include <charconv>
#include <sstream>
#include <stdexcept>

namespace pricing {
using Routes=std::vector<std::string>;
inline std::optional<Routes> routes(int mode,std::string_view text) {
    if (mode<0 || mode>3) return {};
    if (!mode) return Routes{""};
    Routes out;
    if (mode!=1) out.emplace_back();
    do {
        auto split=text.find(',');
        auto part=text.substr(0,split);
        while (part.starts_with(' ')) part.remove_prefix(1);
        while (part.ends_with(' ')) part.remove_suffix(1);
        std::string scheme="socks5h://";
        if (part.starts_with("http://")) {scheme="http://";part.remove_prefix(7);}
        else if (part.starts_with("socks5://")) part.remove_prefix(9);
        else if (part.starts_with("socks5h://")) part.remove_prefix(10);
        auto colon=part.find(':');
        if (!colon || colon==part.npos || colon>253) return {};
        auto host=part.substr(0,colon);
        if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.")!=host.npos ||
            host.starts_with('-') || host.starts_with('.') || host.ends_with('.') || host.find("..")!=host.npos) return {};
        unsigned port=0;
        auto end=part.data()+part.size();
        auto n=std::from_chars(part.data()+colon+1,end,port);
        if (n.ec!=std::errc{} || n.ptr!=end || !port || port>65535) return {};
        auto route=scheme+std::string(part);
        if (std::ranges::find(out,route)==out.end()) out.push_back(route);
        if (split==text.npos) break;
        text.remove_prefix(split+1);
    } while (true);
    return out;
}
inline void checkStatus(Reply& r,unsigned code,unsigned retry) {
    if (code==200) return;
    if (code==429) r.rate=true;
    r.delay=(std::max)({r.delay,code==429 && !retry?appConfig.status429NoRetryMs:code==429?appConfig.status429Ms:appConfig.statusOtherMs,(std::min)(retry,86400u)*1000u});
    throw std::runtime_error("Трейд: HTTP "+std::to_string(code));
}
inline void limits(Reply& reply,const wchar_t* a,const wchar_t* b) {
    while (a && b) {
        unsigned cap,window,used;
        if (swscanf_s(a,L"%u:%u",&cap,&window)!=2 || swscanf_s(b,L"%u",&used)!=1) break;
        const auto& ratio=window>=21600?appConfig.reserveLong:appConfig.reserveShort;
        unsigned reserveAt=unsigned(uint64_t(cap)*ratio.first/ratio.second);
        if (used>=(std::max)(1u,reserveAt)) reply.delay=(std::max)(reply.delay,1000u*((std::min)(window,86400u)+1));
        a=wcschr(a,L','); b=wcschr(b,L','); if(a) ++a; if(b) ++b;
    }
}
inline std::string proxyRequest(Reply& reply,const std::string& proxy,const std::wstring& path,const std::string& body,const std::string& essid={}) {
    wchar_t folder[MAX_PATH]{};
    auto count=GetSystemDirectoryW(folder,MAX_PATH);
    if (!count || count>=MAX_PATH) throw std::runtime_error("Не найдена системная папка Windows");
    auto exe=std::wstring(folder)+L"\\curl.exe";
    auto cmd=L"\""+exe+L"\" -q -s -i --suppress-connect-headers --connect-timeout "+std::to_wstring(appConfig.curlConnectTimeout)+
        L" --max-time "+std::to_wstring(appConfig.curlMaxTime)+
        L" --noproxy \"\" --proxy "+std::wstring(proxy.begin(),proxy.end())+
        L" -A \""+std::wstring(kv::kUserAgentShortW)+L"\" -H \"Accept: application/json\" ";
    if (!essid.empty()) cmd+=L"-H \"Cookie: POESESSID="+std::wstring(essid.begin(),essid.end())+L"\" ";
    if (!body.empty()) {
        cmd+=L"-H \"Content-Type: application/json\" --data-binary \"";
        for (auto c:body) {if (c=='"') cmd+=L'\\';cmd+=c;}
        cmd+=L"\" ";
    }
    cmd+=L"https://www.pathofexile.com/api/trade2/"+path;
    using Handle=std::unique_ptr<void,decltype(&CloseHandle)>;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    HANDLE rd,wr;
    if (!CreatePipe(&rd,&wr,&sa,0)) throw std::runtime_error("Ошибка канала прокси");
    Handle reader(rd,CloseHandle),writer(wr,CloseHandle);
    Handle null(CreateFileW(L"NUL",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr),CloseHandle);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput=wr;si.StartupInfo.hStdInput=si.StartupInfo.hStdError=null.get();
    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    std::vector<unsigned char> storage(size);
    si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size)) throw std::runtime_error("Ошибка запуска прокси");
    std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST,decltype(&DeleteProcThreadAttributeList)> attrs(si.lpAttributeList,DeleteProcThreadAttributeList);
    HANDLE allowed[]{wr,null.get()};
    PROCESS_INFORMATION pi{};
    if (!UpdateProcThreadAttribute(attrs.get(),0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,allowed,sizeof(allowed),nullptr,nullptr) ||
        !CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,nullptr,folder,&si.StartupInfo,&pi))
        throw std::runtime_error("Не удалось запустить системный curl.exe");
    Handle process(pi.hProcess,CloseHandle),thread(pi.hThread,CloseHandle);
    writer.reset();
    std::string data;
    DWORD n=0,rc=0;char buf[8192];
    while (ReadFile(rd,buf,sizeof(buf),&n,nullptr) && n) {
        if (data.size()+n>appConfig.maxTradeReply) throw std::runtime_error("Слишком большой ответ трейда");
        data.append(buf,n);
    }
    if (WaitForSingleObject(process.get(),appConfig.curlWaitMs)!=WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(),&rc)) throw std::runtime_error("Ошибка curl.exe");
    if (rc) {
        reply.offline=data.empty() && (rc==5 || rc==7 || rc==28);
        throw std::runtime_error("Прокси: ошибка curl "+std::to_string(rc));
    }
    auto sep=data.find("\r\n\r\n");
    if (sep==data.npos) throw std::runtime_error("Некорректный ответ прокси");
    std::istringstream headers(data.substr(0,sep));
    std::string line,version;unsigned code=0,retry=0;
    headers>>version>>code;
    std::wstring caps,state;
    while (std::getline(headers,line)) {
        auto i=line.find(':');if (i==line.npos) continue;
        auto key=line.substr(0,i);auto value=line.substr(i+1);
        if (!_stricmp(key.c_str(),"Retry-After")) sscanf_s(value.c_str(),"%u",&retry);
        if (!_stricmp(key.c_str(),"X-Rate-Limit-Ip")) caps.assign(value.begin(),value.end());
        if (!_stricmp(key.c_str(),"X-Rate-Limit-Ip-State")) state.assign(value.begin(),value.end());
    }
    limits(reply,caps.c_str(),state.c_str());
    checkStatus(reply,code,retry);
    return data.substr(sep+4);
}
}
