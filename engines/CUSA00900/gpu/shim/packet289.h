// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// A data copy owned by the recorder. No references into the mutable
// two-way geometry table cross the queue boundary.
namespace Vulkan::MeshDraw {
template<class Handle,class Size, unsigned N>
struct Packed289 {
    alignas(Handle) alignas(Size) std::byte bytes[(sizeof(Handle)+3*sizeof(Size))*N];
    static_assert(sizeof(Handle)==sizeof(Size) && alignof(Handle)==alignof(Size));
    void Set(unsigned n,const Handle* buffers,const Size* offsets,
             const Size* sizes,const Size* strides){
        const size_t a=n*sizeof(Size);
        std::memcpy(bytes,buffers,a);
        std::memcpy(bytes+a,offsets,a);
        std::memcpy(bytes+2*a,sizes,a);
        std::memcpy(bytes+3*a,strides,a);
    }
    static unsigned Space(unsigned n,bool extended){return n*sizeof(Size)*(extended?4:2);}
    template<class Command>
    static void Bind(Command cmd,const std::byte* p,unsigned n,bool extended){
        const auto* handles=reinterpret_cast<const Handle*>(p);
        const auto* offsets=reinterpret_cast<const Size*>(p+sizeof(Handle)*n);
        if(extended)cmd.bindVertexBuffers2(0,n,handles,offsets,
             reinterpret_cast<const Size*>(p+sizeof(Size)*n*2),
             reinterpret_cast<const Size*>(p+sizeof(Size)*n*3));
        else cmd.bindVertexBuffers(0,n,handles,offsets);
    }
};
}
