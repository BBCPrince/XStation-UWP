// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <string>
#include "load407.h"
namespace Map405 {
inline std::atomic<float> fx{},fz{};
inline std::atomic<unsigned> sample{};
inline std::atomic<float> px{1.e6f},py{1.e6f},pz{1.e6f};
inline bool Enabled(){
    static const bool on=[]{
        const char* root=std::getenv("BB_GPU_USER_DIR");
        if(!root)return false;
        auto* file=std::fopen((std::string(root)+"\\xs-map405.on").c_str(),"rb");
        if(!file)return false;
        int ch=std::fgetc(file);std::fclose(file);return ch=='1';
    }();
    return on || Load407::Mode()==2;
}
}
