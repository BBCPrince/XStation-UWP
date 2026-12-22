// Written and consumed by the cache owner only, at draw/dispatch boundaries.
// A missed hint is harmless. The original Liverpool command still services it.
if(Ready481::mail.pending.load(std::memory_order_acquire)){
    Ready481::mail.poll(this,[this](const Ready481::Request& request){
        using Result=Ready481::Result;
        static_assert(TRACKER_BYTES_PER_PAGE==Ready481::Page);
        const auto address=request.address;
        const auto base=Ready481::page(address);
        constexpr auto span=Ready481::Page;
        if(sparse_buffers || !MapDense(&scheduler) || Crowd::Mode()!='O' ||
           completed.checked<4 || completed.invalid || !( (completed.direct+completed.staged)&63 ) ||
           !Ready481::onePage(address,request.bytes) || request.bytes!=8 ||
           (base>>arena_page_bits)>=num_arena_pages)return Result::Declined;
        if(completed.proof && completed.proof->state.load(std::memory_order_acquire)>1)
            return Result::Declined; // let the normal path check the pending comparison
        const auto& tag=Ready481::mail.writers[(base>>12)%Ready481::Slots];
        const auto* mapped=address_space.Get(base>>arena_page_bits);
        if(tag.epoch!=request.epoch || Ready481::page(tag.address)!=base || !tag.tick ||
           !mapped || !mapped->cpu_addr || !mapped->Handle() ||
           tag.handle!=(uintptr_t)static_cast<VkBuffer>(mapped->Handle()) ||
           !mapped->IsInBounds(base,span) || !mapped->is_coherent ||
           mapped->mem_type!=MemoryType::HostCached || mapped->mapped_data.size()!=mapped->SizeBytes())
            return Result::Declined;
        const auto last=completed.Last(base,span);
        if(last!=tag.tick)return Result::Declined;
        if(last>=scheduler.CurrentTick())return Result::Pending;
        if(!scheduler.IsFree(last))return Result::Pending;
        // Reject even one other dirty byte anywhere on the *whole* protected
        // page. A completed adjacent word cannot stand in for an unfinished one.
        Ready481::Word w;
        gpu_modified_ranges.ForEachInRange(base,span,[&](u64 a,u64 z){w.add(a,z);});
        if(!w.exact(base) || w.start!=tag.address ||
           !memory_tracker->IsRegionGpuModified(base,span) ||
           memory_tracker->IsRegionCpuModified(base,span) ||
           memory->ClampRangeSize(base,span)!=span ||
           request.epoch!=Ready481::mail.epoch.load(std::memory_order_acquire))
            return Result::Declined;
        const auto offset=w.start-mapped->cpu_addr;
        Read479::Sample timing;
        timing.flags=Read479::Write|Read479::Direct|Read479::Eligible|2048u;
        timing.bytes=4;timing.slices=1;
        if(offset>mapped->SizeBytes()-4 ||
           !memory->TryWriteBacking(std::bit_cast<u8*>(w.start),mapped->mapped_data.data()+offset,4))
            return Result::Declined;
        const auto copied=Route478::us();
        gpu_modified_ranges.Subtract(w.start,4);
        memory_tracker->UnmarkRegionAsGpuModified(base,span);
        if(request.write)memory_tracker->MarkRegionAsCpuModified(address,request.bytes);
        ++completed.direct;
        timing.copy=copied-timing.start;
        timing.release=Route478::us()-copied;
        timing.emit(request.start,Crowd::serial.load(std::memory_order_relaxed),address,request.bytes,{base,base+span},0);
        return Result::Delivered;
    });
}
