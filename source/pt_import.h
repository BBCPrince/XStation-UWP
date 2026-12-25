// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <fileapifromapp.h>
#include <string>
#include <cstring>
#include "pkg_extract.h"

namespace PtPkg {
constexpr char content[]="UP4511-CUSA01127_00-PPPPPPPPTTTTTTTT";
constexpr uint64_t size=1345257472, extracted=421978112+892291044+93248, required=extracted+(512ull<<20);
inline bool Header(const uint8_t (&b)[0x40 + sizeof(content)]){return !memcmp(b,"\x7f""CNT",4)&&!memcmp(b+0x40,content,sizeof(content)-1);}
inline bool Matches(const PkgInfo& h){return h.contentId==content && h.pkgSize==size && h.contentType==0x1a;}
inline bool Ready(const std::wstring& data) {
    for (const auto& pair : {std::pair{L"\\chunk1.psarc",421978112u}, {L"\\texture.qar",892291044u}, {L"\\pathid_list_ps4.bin",93248u}}) {
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if(!GetFileAttributesExFromAppW((data+pair.first).c_str(),GetFileExInfoStandard,&attrs) ||
           (attrs.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
           attrs.nFileSizeHigh || attrs.nFileSizeLow!=pair.second)return false;
    }
    return true;
}
inline bool Copy(const std::wstring& path, const std::wstring& data,PkgProgress* progress,
                 const std::atomic<bool>* cancel,std::wstring& error,uint64_t space) {
    error.clear();
    if (cancel && *cancel){error=L"Cancelled.";return false;}
    if (space && space<required) {error=L"Not enough storage to import P.T.";return false;}
    if (Ready(data)) {error=L"P.T. already exists. The existing copy is unchanged.";return false;}
    using ImportFn=int(*)(const wchar_t*,const wchar_t*);
#ifdef PT_IMPORT_TEST
    static HMODULE module=LoadLibraryExW(L"PtImport.dll",nullptr,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    static HMODULE module=LoadPackagedLibrary(L"PtImport.dll",0);
#endif
    const auto fn=module?reinterpret_cast<ImportFn>(GetProcAddress(module,"PtCopyGame")):nullptr;
    if(!fn){error=L"The P.T. importer is unavailable.";return false;}
    std::wstring temp=data+L".pt-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    if(!CreateDirectoryFromAppW(temp.c_str(),nullptr)){error=L"Could not create a P.T. staging directory.";return false;}
    if(progress){progress->total=extracted;progress->filesTotal=3;progress->done=0;progress->files=0;}
    int rc=fn(path.c_str(),temp.c_str());
    bool ok=rc==0 && Ready(temp) && !(cancel && *cancel);
    if(ok) {
        // Only an empty placeholder may be removed. Existing content is never replaced.
        if(GetFileAttributesW(data.c_str())!=INVALID_FILE_ATTRIBUTES){
            WIN32_FILE_ATTRIBUTE_DATA attr{};
            ok=GetFileAttributesExFromAppW(data.c_str(),GetFileExInfoStandard,&attr) &&
                !(attr.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) && RemoveDirectoryFromAppW(data.c_str());
        }
        if(ok)ok=MoveFileFromAppW(temp.c_str(),data.c_str())!=FALSE;
    }
    if(!ok){
        for(auto name:{L"chunk1.psarc",L"texture.qar",L"pathid_list_ps4.bin",L"source.txt"})
            DeleteFileFromAppW((temp+L"\\"+name).c_str());
        RemoveDirectoryFromAppW(temp.c_str());
        error=rc==3?L"This copy does not match the tested US P.T. 1.00 package.":L"P.T. import failed ("+std::to_wstring(rc)+L"). No installed game was replaced.";
        return false;
    }
    if(progress){progress->done=extracted;progress->files=3;}
    return true;
}
}
