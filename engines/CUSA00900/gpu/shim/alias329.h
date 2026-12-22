// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdio>
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
namespace XsAlias {
// Stencil planes have a separate guest address. Attachment metadata remains
// valid for other draws, but it cannot redirect a four-channel color sample.
inline bool Stencil(vk::Format requested, bool storage) {
    return !storage && Vulkan::LiverpoolToVK::IsFormatStencilCompatible(requested);
}
inline bool CanSampleDepth(vk::Format backing, vk::Format requested, bool has_stencil) {
    if(backing==requested)return true;
    if(Stencil(requested,false))return has_stencil;
    if(!Vulkan::LiverpoolToVK::IsFormatDepthCompatible(requested))return false;
    return (backing==vk::Format::eD16Unorm || backing==vk::Format::eD16UnormS8Uint)
         == (requested==vk::Format::eD16Unorm || requested==vk::Format::eR16Unorm);
}
inline void Note(const char* path,unsigned long long address,vk::Format actual,
                 vk::Format request, unsigned w,unsigned h){
    static std::atomic<unsigned> count{0};
    const unsigned n=++count;
    if(n<=8 || (n&(n-1))==0)
        std::printf("XsAlias path=%s n=%u at=%llx from=%u requested=%u size=%ux%u\n",
                    path,n,address,unsigned(actual),unsigned(request),w,h);
}
template<class Cache,class Image,class Desc>
inline auto Associated(Cache& cache,Image& image,const Desc& desc) {
    if(!image.depth_id)return decltype(image.depth_id){};
    if(!Stencil(desc.view_info.format,desc.view_info.is_storage)){
        Note("link",image.info.guest_address,image.info.pixel_format,
             desc.view_info.format,image.info.size.width,image.info.size.height);
        return decltype(image.depth_id){};
    }
    return cache.GetAssociatedDepth(image);
}
}
