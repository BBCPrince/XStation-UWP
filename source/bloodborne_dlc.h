// SPDX-License-Identifier: GPL-2.0-or-later
// US Bloodborne v1.09. These metadata-only packages have no game filesystem.
// Keep the original input and its actual SFO and icon in the per-title offline library.
#pragma once
#include <windows.h>
#include <fileapifromapp.h>
#include <bcrypt.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <mutex>

namespace BloodborneDlc {
constexpr DWORD Bytes = 1u << 20;
struct Entry { const char *label, *title, *sha256; };
inline constexpr Entry catalog[] = {
    {"SPEXPANSIONDLC03", "The Old Hunters", "0317a36240ceba8a80027faf54f8cd62b047ac5fbd4895b986fc1f2e834c7237"},
    {"SPDLCMESSENGER00", "Messenger Yharnam Hat", "6168a7e26c39ad4e75bd725e7677c3d92df9bf7226541711e73e32dee851fc32"},
    {"SPDLCMESSENGER01", "Messenger Top Hat", "dc52c2adaf4b06975b7313e29aac9a9268f33369668cc5e25cd00aae15cdc675"}
};
inline std::wstring Wide(const char* s) { return {s,s+std::strlen(s)}; }
inline const Entry* Identify(const std::vector<uint8_t>& data) {
    if (data.size()!=Bytes || std::memcmp(data.data(),"\x7f" "CNT",4) ||
        std::memcmp(data.data()+64,"UP9000-CUSA00900_00-",20)) return nullptr;
    for(const auto& entry:catalog) {
        if (std::memcmp(data.data()+84,entry.label,16)) continue;
        BCRYPT_ALG_HANDLE alg{};
        if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return nullptr;
        BCRYPT_HASH_HANDLE hash{};
        unsigned char digest[32]{};
        const bool ok=BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0 &&
            BCryptHashData(hash,const_cast<PUCHAR>(data.data()),Bytes,0)>=0 &&
            BCryptFinishHash(hash,digest,sizeof digest,0)>=0;
        if(hash)BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg,0);
        if(!ok)return nullptr;
        const char* hex="0123456789abcdef";
        for(unsigned i=0;i<32;++i)
            if(entry.sha256[2*i]!=hex[digest[i]>>4] || entry.sha256[2*i+1]!=hex[digest[i]&15])return nullptr;
        return &entry;
    }
    return nullptr;
}
inline bool Read(const std::wstring& file,std::vector<uint8_t>& data) {
    data.clear();
    HANDLE h=CreateFileFromAppW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size{};DWORD n=0;
    if(GetFileSizeEx(h,&size)&&size.QuadPart==Bytes){
        data.resize(Bytes);
        if(!ReadFile(h,data.data(),Bytes,&n,nullptr)||n!=Bytes)data.clear();
    }
    CloseHandle(h);return data.size()==Bytes;
}
inline bool Write(const std::wstring& file,const uint8_t* p,DWORD size){
    HANDLE h=CreateFileFromAppW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    DWORD n=0;
    bool ok=WriteFile(h,p,size,&n,nullptr)&&n==size&&FlushFileBuffers(h);
    CloseHandle(h);return ok;
}
inline std::wstring Root(const std::wstring& local) {
    return local+L"\\Titles\\CUSA00900\\game-user\\addcont\\CUSA00900";
}
inline std::wstring Summary(const std::wstring& local) {
    unsigned count=0;
    for(const auto& item:catalog) {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if(GetFileAttributesExFromAppW((Root(local)+L"\\"+Wide(item.label)+L"\\sce_sys\\param.sfo").c_str(),
            GetFileExInfoStandard,&info)&&info.nFileSizeLow)++count;
    }
    return count? L"   \u00b7   "+std::to_wstring(count)+L" DLC installed":L"";
}
inline bool Install(const std::wstring& local,const std::vector<uint8_t>& data,std::wstring& message) {
    const auto* item=Identify(data);
    if(!item){message=L"Unsupported or damaged DLC. Use a supported US Bloodborne add-on PKG.";return false;}
    if(local.empty()){message=L"Local app storage is unavailable.";return false;}
    static std::mutex lock;
    std::lock_guard<std::mutex> guard(lock);
    const auto title=Wide(item->title), label=Wide(item->label);
    message=L"Could not store "+title+L". Check free space in app storage.";
    auto make=[](const std::wstring& path){
        if(CreateDirectoryFromAppW(path.c_str(),nullptr))return true;
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        return GetLastError()==ERROR_ALREADY_EXISTS && GetFileAttributesExFromAppW(path.c_str(),GetFileExInfoStandard,&attr) &&
            (attr.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))==FILE_ATTRIBUTE_DIRECTORY;
    };
    std::wstring dir=local;
    for(auto part:{L"Titles",L"CUSA00900",L"game-user",L"addcont",L"CUSA00900"}){
        dir+=L"\\";dir+=part;if(!make(dir))return false;
    }
    const auto dest=dir+L"\\"+label;
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if(GetFileAttributesExFromAppW(dest.c_str(),GetFileExInfoStandard,&attrs)){
        std::vector<uint8_t> previous;
        if(!(attrs.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) && Read(dest+L"\\content.pkg",previous)&&previous==data){
            message=title+L" is already installed.";return true;
        }
        message=L"Existing DLC folder left untouched for "+title+L".";return false;
    }
    // A dot-prefixed directory is ignored by AppContent, even after an interrupted write.
    const auto tmp=dir+L"\\.install-"+label, sys=tmp+L"\\sce_sys";
    if(!make(tmp)||!make(sys))return false;
    auto clean=[&]{
        DeleteFileFromAppW((sys+L"\\param.sfo").c_str()); DeleteFileFromAppW((sys+L"\\icon0.png").c_str());
        DeleteFileFromAppW((tmp+L"\\content.pkg").c_str());
    };
    clean();
    auto be=[&](size_t i){return uint32_t(data[i])<<24|uint32_t(data[i+1])<<16|uint32_t(data[i+2])<<8|data[i+3];};
    auto entry=[&](uint32_t wanted,const wchar_t* name){
        const uint32_t count=be(16), offset=be(24);
        if(offset>Bytes || count>(Bytes-offset)/32)return false;
        for(uint32_t i=0;i<count;i++){
            auto at=offset+32*i;
            if(be(at)!=wanted)continue;
            auto start=be(at+16),size=be(at+20);
            return size&&start<Bytes&&size<=Bytes-start&&Write(sys+name,data.data()+start,size);
        }
        return false;
    };
    if(!entry(0x1000,L"\\param.sfo")||!entry(0x1200,L"\\icon0.png")||
       !Write(tmp+L"\\content.pkg",data.data(),Bytes)||!MoveFileFromAppW(tmp.c_str(),dest.c_str())){
        clean();RemoveDirectoryFromAppW(sys.c_str());RemoveDirectoryFromAppW(tmp.c_str());return false;
    }
    message=title+L" installed. Launch Bloodborne 1.09 to use it.";return true;
}
}
