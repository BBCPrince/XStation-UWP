// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdlib>
#include <string>
#include <cstdio>
#include <vector>
namespace XsPrep {
inline int Mode() {
    static const int mode=[]{
        const char* path=std::getenv("BB_GPU_USER_DIR");
        if(!path)return 0;
        auto name=std::string(path)+"\\xs-prep196.txt";
        if(auto* f=std::fopen(name.c_str(),"rb")){
            int m=std::fgetc(f);
            std::fclose(f);
            if(m=='1'||m=='2')return m-'0';
        }
        return 0;
    }();
    return mode;
}
#ifdef XS_TRAINING
extern "C" unsigned long long __llvm_profile_get_size_for_buffer();
extern "C" int __llvm_profile_write_buffer(char*);
extern "C" void __llvm_profile_reset_counters();
inline void Train(unsigned long long frame) {
    // One explicit reset and export, requested by the test harness.
    if(frame%90)return;
    static int phase=0;
    const char* path=std::getenv("BB_GPU_USER_DIR");
    if(!path||phase==2)return;
    const auto dir=std::string(path)+"\\xs196-";
    if(auto* f=std::fopen((dir+(phase?"end.txt":"begin.txt")).c_str(),"rb")){
        std::fclose(f);
    }else return;
    if(phase==0){
        ++phase;__llvm_profile_reset_counters();
        std::printf("XsTrain start %llu\n",frame);return;
    }
    const auto n=__llvm_profile_get_size_for_buffer();
    if(n==0||n>32u*1024*1024){std::printf("XsTrain bad size %llu\n",n);phase=2;return;}
    std::vector<char> data(n);
    if(__llvm_profile_write_buffer(data.data())!=0){std::puts("XsTrain export failed");return;}
    if(auto* f=std::fopen((dir+"cpu.profraw").c_str(),"wb")){
        const bool ok=std::fwrite(data.data(),1,n,f)==n;
        if(!std::fclose(f)&&ok){phase=2;std::printf("XsTrain saved %llu %llu\n",n,frame);}
    }
}
#else
inline void Train(unsigned long long){}
#endif
}
