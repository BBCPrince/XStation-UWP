// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/serdes.h"
#include "core/emulator_settings.h"
#include "shader_recompiler/frontend/fetch_shader.h"
#include "shader_recompiler/info.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include <chrono>
#include "bb_cache_id.h"
#include "bb_port_fixes.h" // ports 2026-12-08
thread_local bool xs_recipe_decoding = false;
extern thread_local bool g_cache_load_throws; // assert.cpp, audit 2026-12-05
#include <cstdio>
#include "trace445.h"
#include "layout446.h"
namespace Trace445 {
thread_local State t;
}
extern "C" void xs_dump445() noexcept {
    // Called only from the existing warm-up fault handler, before exiting.
    auto& t=Trace445::t;
    t.dump(stderr);
    // The exported driver log survives a subsequent startup.
    const char* dir=std::getenv("BB_GPU_USER_DIR");
    if(!dir || !*dir)return;
    char path[2048];
    int len=std::snprintf(path,sizeof(path),"%s\\dzn-pipelines.log",dir);
    if(len>0 && size_t(len)<sizeof(path)) {
        if(auto* f=std::fopen(path,"ab")) {t.dump(f);std::fclose(f);}
    }
}

namespace Serialization {
/* You should increment versions below once corresponding serialization scheme is changed. */
static constexpr u32 ShaderBinaryVersion = 15u; // Null image accesses are constants/no-ops
static constexpr u32 ShaderMetaVersion = 10u; // Demote capability in the shader profile
static constexpr u32 PipelineKeyVersion = 9u; // Null buffer specialization and auxiliary geometry
} // namespace Serialization

#include <cwchar>
#include <filesystem>
#include <iterator>
#include <string>
// audit round 3: read by the fault handler (probe.c) while the warm-up runs
extern "C" {
volatile int bb_warmup_active = 0;
wchar_t bb_warmup_uuid_path[1024] = {};
}

namespace Vulkan {
std::filesystem::path BbPipelineCacheDir(); // vk_pipeline_cache.cpp, audit round 3

void RegisterPipelineData(const ComputePipelineKey& key,
                          ComputePipeline::SerializationSupport& sdata) {
    if (!Storage::DataBase::Instance().IsOpened()) {
        return;
    }

    Serialization::Archive ar{};
    Serialization::Writer pldata{ar};

    pldata.Write(Serialization::PipelineKeyVersion);
    pldata.Write(u32{1}); // compute

    key.Serialize(ar);
    sdata.Serialize(ar);

    Storage::DataBase::Instance().Save(Storage::BlobType::PipelineKey,
                                       fmt::format("c_{:#018x}", key.value), ar.TakeOff());
}

void RegisterPipelineData(const GraphicsPipelineKey& key, u64 hash,
                          GraphicsPipeline::SerializationSupport& sdata) {
    if (!Storage::DataBase::Instance().IsOpened()) {
        return;
    }

    Serialization::Archive ar{};
    Serialization::Writer pldata{ar};

    pldata.Write(Serialization::PipelineKeyVersion);
    pldata.Write(u32{0}); // graphics

    key.Serialize(ar);
    sdata.Serialize(ar);

    Storage::DataBase::Instance().Save(Storage::BlobType::PipelineKey,
                                       fmt::format("g_{:#018x}", hash), ar.TakeOff());
}

void RegisterShaderMeta(const Shader::Info& info,
                        const std::optional<Shader::Gcn::FetchShaderData>& fetch_shader_data,
                        const Shader::StageSpecialization& spec, size_t perm_hash,
                        size_t perm_idx) {
    if (!Storage::DataBase::Instance().IsOpened()) {
        return;
    }

    Serialization::Archive ar;
    Serialization::Writer meta{ar};

    meta.Write(Serialization::ShaderMetaVersion);
    meta.Write(Serialization::ShaderBinaryVersion);

    meta.Write(perm_hash);
    meta.Write(perm_idx);

    spec.Serialize(ar);
    info.Serialize(ar);

    Storage::DataBase::Instance().Save(Storage::BlobType::ShaderMeta,
                                       fmt::format("{:#018x}", perm_hash), ar.TakeOff());
}

void RegisterShaderBinary(std::vector<u32>&& spv, u64 pgm_hash, size_t perm_idx) {
    if (!Storage::DataBase::Instance().IsOpened()) {
        return;
    }

    Storage::DataBase::Instance().Save(Storage::BlobType::ShaderBinary,
                                       fmt::format("{:#018x}_{}", pgm_hash, perm_idx),
                                       std::move(spv));
}

// audit round 3: whether the saved metadata at this permutation holds the same specialization (then the number
// is this variant's own and may be written again). One that cannot load (other versions, damaged) counts as same.
bool BbSavedSpecMatches(u64 perm_hash, const Shader::StageSpecialization& spec) {
    std::vector<u8> data;
    Storage::DataBase::Instance().Load(Storage::BlobType::ShaderMeta, fmt::format("{:#018x}", perm_hash), data);
    if (data.empty()) {
        return true;
    }
    const bool throws = g_cache_load_throws;
    g_cache_load_throws = true;
    bool same = true;
    try {
        Serialization::Archive ar{std::move(data)};
        Serialization::Reader meta{ar};
        u32 meta_version{}, binary_version{};
        meta.Read(meta_version);
        meta.Read(binary_version);
        if (meta_version == Serialization::ShaderMetaVersion && binary_version == Serialization::ShaderBinaryVersion) {
            u64 saved_hash{};
            size_t saved_idx{};
            meta.Read(saved_hash);
            meta.Read(saved_idx);
            Shader::StageSpecialization saved{};
            saved.info = spec.info;
            saved.Deserialize(ar);
            same = spec == saved;
        }
    } catch (const std::exception&) {
        same = true;
    }
    g_cache_load_throws = throws;
    return same;
}

bool LoadShaderMeta(Serialization::Archive& ar, Shader::Info& info,
                    std::optional<Shader::Gcn::FetchShaderData>& fetch_shader_data,
                    Shader::StageSpecialization& spec, size_t& perm_idx) {
    Serialization::Reader meta{ar};

    u32 meta_version{};
    meta.Read(meta_version);
    if (meta_version != Serialization::ShaderMetaVersion) {
        return false;
    }

    u32 binary_version{};
    meta.Read(binary_version);
    if (binary_version != Serialization::ShaderBinaryVersion) {
        return false;
    }

    u64 perm_hash_ar{};
    meta.Read(perm_hash_ar);
    meta.Read(perm_idx);

    spec.Deserialize(ar);
    info.Deserialize(ar);

    // Motion vertex shaders embed session-local buffer device addresses. They must be
    // recompiled for the current allocation, never loaded from a previous process.
    if (info.hw_stage == Shader::HwStage::Vertex && spec.runtime_info.hw.vs.motion_vectors) {
        return false;
    }

    // ports 2026-12-08 (Supermedo 1.9.8.5): only a stage with a fetch shader sets it, as the run-time path does.
    // The geometry stage loads after the vertex stage and has none: it cleared the vertex stage's.
    if (spec.fetch_shader_data || !BbPortFixes::VertexZero()) {
        fetch_shader_data = spec.fetch_shader_data;
    }
    return true;
}

void ComputePipelineKey::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer key{ar};
    key.Write(value);
}

bool ComputePipelineKey::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader key{ar};
    key.Read(value);
    return true;
}

void ComputePipeline::SerializationSupport::Serialize(Serialization::Archive& ar) const {
    // Nothing here yet
    return;
}

bool ComputePipeline::SerializationSupport::Deserialize(Serialization::Archive& ar) {
    // Nothing here yet
    return true;
}

bool PipelineCache::LoadComputePipeline(Serialization::Archive& ar) {
    compute_key.Deserialize(ar);
    Trace445::t.log.add("compute key=%016llx\n",(unsigned long long)compute_key.value);

    ComputePipeline::SerializationSupport sdata{};
    sdata.Deserialize(ar);

    std::vector<u8> meta_blob;
    Storage::DataBase::Instance().Load(Storage::BlobType::ShaderMeta,
                                       fmt::format("{:#018x}", compute_key.value), meta_blob);
    if (meta_blob.empty()) {
        return false;
    }

    Serialization::Archive meta_ar{std::move(meta_blob)};

    if (!LoadPipelineStage(meta_ar, 0)) {
        return false;
    }

    const auto [it, is_new] = compute_pipelines.try_emplace(compute_key);
    ASSERT(is_new);

    it.value() =
        std::make_unique<ComputePipeline>(instance, scheduler, desc_heap, profile, *pipeline_cache,
                                          compute_key, *sel.infos[0], sel.modules[0], sdata, true);

    sel.infos.fill(nullptr);
    sel.modules.fill(nullptr);

    // bbport: a cached pipeline the driver cannot create (a new driver, or one saved by a build
    // that stopped on it) stopped every start here. It is compiled again when the game uses it.
    if (!it.value()->IsValid()) {
        compute_pipelines.erase(compute_key);
        return false;
    }
    return true;
}

void GraphicsPipelineKey::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer key{ar};

    key.Write(this, sizeof(*this));
}

bool GraphicsPipelineKey::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader key{ar};

    key.Read(this, sizeof(*this));
    return true;
}

void GraphicsPipeline::SerializationSupport::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer sdata{ar};

    sdata.Write(&vertex_attributes, sizeof(vertex_attributes));
    sdata.Write(&vertex_bindings, sizeof(vertex_bindings));
    sdata.Write(&divisors, sizeof(divisors));
    sdata.Write(multisampling);
    sdata.Write(tcs);
    sdata.Write(tes);
    sdata.Write(geometry);
}

bool GraphicsPipeline::SerializationSupport::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader sdata{ar};

    sdata.Read(&vertex_attributes, sizeof(vertex_attributes));
    sdata.Read(&vertex_bindings, sizeof(vertex_bindings));
    sdata.Read(&divisors, sizeof(divisors));
    sdata.Read(multisampling);
    sdata.Read(tcs);
    sdata.Read(tes);
    sdata.Read(geometry);
    return true;
}

bool PipelineCache::LoadGraphicsPipeline(Serialization::Archive& ar) {
    sel.graphics_key.Deserialize(ar);
    Trace445::t.log.add("graphics key=%016llx motion=%d\n",(unsigned long long)std::hash<GraphicsPipelineKey>{}(sel.graphics_key),int(sel.graphics_key.motion_vectors));

    // bbport: motion-vector pipelines are never preloaded. Their vertex shader embeds session-
    // local buffer addresses (see LoadShaderMeta), and the shader metadata is stored once per
    // program, not per permutation: the meta found for a motion pipeline's stages could be the
    // plain permutation, so LoadShaderMeta's motion check missed it and the preload built the
    // 8-attachment motion key with plain shaders. The AMD driver refused some of these
    // (ErrorUnknown: the startup crash), and the ones it accepted were registered under the
    // motion key without motion output. Built at first use instead, like the vertex shaders.
    if (sel.graphics_key.motion_vectors) {
        return false;
    }

    GraphicsPipeline::SerializationSupport sdata{};
    sdata.Deserialize(ar);

    for (int stage_idx = 0; stage_idx < MaxShaderStages; ++stage_idx) {
        const auto& hash = sel.graphics_key.stage_hashes[stage_idx];
        if (!hash) {
            continue;
        }

        std::vector<u8> meta_blob;
        Storage::DataBase::Instance().Load(Storage::BlobType::ShaderMeta,
                                           fmt::format("{:#018x}", hash), meta_blob);
        Trace445::t.log.add("metadata slot=%u key=%016llx bytes=%zu\n",unsigned(stage_idx),(unsigned long long)hash,meta_blob.size());
        if (meta_blob.empty()) {
            Trace445::t.log.add("rejected=missing_meta\n");
            return false;
        }

        Serialization::Archive meta_ar{std::move(meta_blob)};

        if (!LoadPipelineStage(meta_ar, stage_idx)) {
            return false;
        }
    }

    const auto [it, is_new] = graphics_pipelines.try_emplace(sel.graphics_key);
    ASSERT(is_new);

    it.value() = std::make_unique<GraphicsPipeline>(
        instance, scheduler, desc_heap, profile, sel.graphics_key, *pipeline_cache, sel.infos,
        sel.runtime_infos, sel.fetch_shader, sel.modules, sdata, true);

    sel.infos.fill(nullptr);
    sel.modules.fill(nullptr);
    sel.fetch_shader.reset();

    // bbport: as for compute pipelines, a failed one is left to compile when the game uses it.
    if (!it.value()->IsValid()) {
        graphics_pipelines.erase(sel.graphics_key);
        return false;
    }
    return true;
}

bool PipelineCache::LoadPipelineStage(Serialization::Archive& ar, size_t stage) {
    auto program = std::make_unique<Program>();
    Shader::StageSpecialization spec{};
    spec.info = &program->info;
    size_t perm_idx{};
    auto& trace=Trace445::t;
    trace.log.add("decode slot=%zu\n",stage);
    if (!LoadShaderMeta(ar, program->info, sel.fetch_shader, spec, perm_idx)) {
        trace.log.add("rejected=metadata\n");
        return false;
    }

    std::vector<u32> spv{};
    Storage::DataBase::Instance().Load(Storage::BlobType::ShaderBinary,
                                       fmt::format("{:#018x}_{}", program->info.pgm_hash, perm_idx),
                                       spv);
    trace.log.add("shader slot=%zu program=%016llx perm=%zu sw_stage=%u buffers=%zu images=%zu samplers=%zu\n",stage,
        (unsigned long long)program->info.pgm_hash,perm_idx,unsigned(program->info.sw_stage),size_t(program->info.buffers.size()),
        size_t(program->info.images.size()),size_t(program->info.samplers.size()));
    trace.shader(stage,spv.data(),spv.size());
    if (spv.empty()) {
        trace.log.add("rejected=missing_spv\n");
        return false;
    }

    // The same permutation index may denote a different binding base on another cache.
    // Count in layout order, including descriptor array spans, just like BuildDescSetLayout.
    auto bindingEnd = [](const Shader::Info& s, u32 at) {
        at += u32(s.buffers.size() + s.samplers.size());
        for (const auto& im : s.images) at += im.NumBindings(s);
        return at;
    };
    u32 first = 0;
    for (size_t i = 0; i < stage; ++i)
        if (sel.infos[i]) first = bindingEnd(*sel.infos[i], first);
    const auto& info = program->info;
    const auto end = bindingEnd(info, first);
    const auto validBinding = [&](u32 b) {
        if (b < first || b >= end) return false;
        u32 pos = first + u32(info.buffers.size());
        if (b < pos) return true;
        for (const auto& im : info.images) {
            if (b == pos) return true;
            pos += im.NumBindings(info);
        }
        return b >= pos;
    };
    if ((end != first && spec.start.unified != first) ||
        !Warm446::accepts(std::span<const u32>{spv}, validBinding)) {
        std::fprintf(stderr,"XsGuard446 rejected=%s slot=%zu expected=%u..%u saved_start=%u\n",
                     trace.file,stage,first,end,unsigned(spec.start.unified));
        trace.log.add("rejected=binding_layout\n");
        return false;
    }

    // Permutation hash depends on shader variation index. To prevent collisions, we need insert it
    // at the exact position rather than append

    vk::ShaderModule module{};

    auto [it_pgm, new_program] = program_cache.try_emplace(program->info.pgm_hash);
    if (new_program) {
        module = CompileSPV(spv, instance.GetDevice());
        it_pgm.value() = std::move(program);
    } else {
        const auto& it = std::ranges::find(it_pgm.value()->modules, spec, &Program::Module::spec);
        if (it != it_pgm.value()->modules.end()) {
            // A matching permutation is valid only at its original index. A different index means
            // the store holds entries from more than one cache generation, so this pipeline is
            // left to compile at runtime.
            const auto idx = std::distance(it_pgm.value()->modules.begin(), it);
            if (perm_idx != idx) {
                trace.log.add("rejected=permutation actual=%zu\n",size_t(idx));
                LOG_WARNING(Render_Vulkan,
                            "Cached permutation {} of {}_{:x} conflicts with index {}, skipping "
                            "preload",
                            perm_idx, program->info.hw_stage, program->info.pgm_hash, idx);
                return false;
            }
            trace.log.add("module=reused\n");
            module = it->module;
        } else {
            module = CompileSPV(spv, instance.GetDevice());
        }
    }
    // When the program already existed, the temporary Info above is about to
    // disappear. Retain the specialization's owner for the lifetime of the cache.
    spec.info = &it_pgm.value()->info;
    it_pgm.value()->InsertPermut(module, std::move(spec), perm_idx);

    sel.infos[stage] = &it_pgm.value()->info;
    sel.modules[stage] = module;
    trace.saveStage(stage);
    trace.log.add("loaded slot=%zu module=%d\n",stage,int(bool(module)));

    return true;
}

void PipelineCache::WarmUp() {
    if (!EmulatorSettings.IsPipelineCacheEnabled()) {
        return;
    }

    const auto warmup_start = std::chrono::steady_clock::now();
    Storage::DataBase::Instance().Open();

    // Serialized shaders are local to this driver/GPU and renderer profile.
    const auto uuid = BB_CACHE_ID(instance, sizeof(Shader::Profile)); // audit 2026-12-05: not the driver file time
    static_assert(Serialization::PipelineKeyVersion == 9u, "update BB_CACHE_ID (bb_cache_id.h)");
    std::vector<u8> cached_uuid;
    Storage::DataBase::Instance().Load(Storage::BlobType::ShaderProfile, "driver_uuid", cached_uuid);
    const std::vector<u8> current_uuid(uuid.begin(), uuid.end());
    const bool matching_driver = cached_uuid == current_uuid;

    // Check if cache is compatible
    std::vector<u8> profile_data{};
    Storage::DataBase::Instance().Load(Storage::BlobType::ShaderProfile, "profile", profile_data);
    if (profile_data.empty() || !matching_driver) {
        if (!matching_driver) Storage::DataBase::Instance().Clear();
        Storage::DataBase::Instance().FinishPreload();

        profile_data.resize(sizeof(profile));
        std::memcpy(profile_data.data(), &profile, sizeof(profile));
        Storage::DataBase::Instance().Save(Storage::BlobType::ShaderProfile, "profile",
                                           std::move(profile_data));
        Storage::DataBase::Instance().Save(Storage::BlobType::ShaderProfile, "driver_uuid",
                                           std::vector<u8>(current_uuid));
        std::printf("Pipeline cache: cold start; saving learned shaders and pipelines for next startup\n");
        return;
    }
    if (profile_data.size() != sizeof(Shader::Profile)) {
        LOG_WARNING(Render, "Pipeline cache profile has unexpected size ({} != {})",
                    profile_data.size(), sizeof(Shader::Profile));
    }
    Shader::Profile cached_profile{};
    if (profile_data.size() == sizeof(Shader::Profile)) {
        std::memcpy(&cached_profile, profile_data.data(), sizeof(cached_profile));
    }
    if (profile_data.size() != sizeof(Shader::Profile) || cached_profile != profile) {
        // bbport: upstream closed the cache for the session here, so it was never rewritten
        // and every later session compiled every shader again (stutters on each new area).
        // Start a fresh cache for this build and GPU instead.
        LOG_WARNING(Render, "Pipeline cache isn't compatible with current system: rebuilding it");
        Storage::DataBase::Instance().Clear();
        Storage::DataBase::Instance().FinishPreload();
        profile_data.resize(sizeof(profile));
        std::memcpy(profile_data.data(), &profile, sizeof(profile));
        Storage::DataBase::Instance().Save(Storage::BlobType::ShaderProfile, "profile",
                                           std::move(profile_data));
        Storage::DataBase::Instance().Save(Storage::BlobType::ShaderProfile, "driver_uuid",
                                           std::vector<u8>(current_uuid));
        std::printf("Pipeline cache: renderer profile changed; rebuilding cache\n");
        return;
    }

    std::printf("Pipeline cache: startup warmup beginning\n");
    if (const auto dir = BbPipelineCacheDir(); !dir.empty()) { // audit round 3
        const std::wstring path = (dir / "driver_uuid.bin").wstring();
        if (path.size() < std::size(bb_warmup_uuid_path)) {
            std::wmemcpy(bb_warmup_uuid_path, path.c_str(), path.size() + 1);
            bb_warmup_active = 1;
        }
    }
    std::fflush(stdout);
    u32 num_pipelines{};
    u32 num_total_pipelines{};
    u32 damaged_files{};

    Storage::DataBase::Instance().ForEachBlob(
        Storage::BlobType::PipelineKey, [&](std::vector<u8>&& data) {
            // Rejection can leave partial state. Do not inherit it on the next entry.
            sel.infos.fill(nullptr);
            sel.modules.fill(nullptr);
            sel.fetch_shader.reset();
            ++num_total_pipelines;
            auto& trace=Trace445::t;
            trace.begin(num_total_pipelines,data.data(),data.size());

            Serialization::Archive ar{std::move(data)};
            Serialization::Reader pldata{ar};

            u32 version{};
            pldata.Read(version);
            trace.log.add("cache_version=%u\n",version);
            if (version != Serialization::PipelineKeyVersion) {
                trace.finish(false);
                return;
            }

            u32 is_compute{};
            pldata.Read(is_compute);

            bool result{};
            g_cache_load_throws = true; // audit 2026-12-05: a damaged file skips its pipeline
            try {
                if (is_compute) {
                    result = LoadComputePipeline(ar);
                } else {
                    result = LoadGraphicsPipeline(ar);
                }
            } catch (const std::exception&) {
                trace.log.add("rejected=decode_exception\n");
                result = false;
                ++damaged_files;
            }
            g_cache_load_throws = false;

            trace.finish(result);
            if (result) {
                ++num_pipelines;
            }
        });

    sel.infos.fill(nullptr);
    sel.modules.fill(nullptr);
    sel.fetch_shader.reset();
    bb_warmup_active = 0; // audit round 3
    std::fprintf(stderr,"XsWarm445 complete entries=%u loaded=%u rejected=%u mismatched_slots=%u\n",
                 num_total_pipelines,num_pipelines,Trace445::t.rejects,Trace445::t.mismatches);
    std::fflush(stderr);
    LOG_INFO(Render, "Preloaded {} pipelines", num_pipelines);
    if (num_total_pipelines > num_pipelines) {
        LOG_WARNING(Render, "{} stale pipelines were found. Consider re-generating the cache",
                    num_total_pipelines - num_pipelines);
    }

    if (damaged_files) {
        // audit 2026-12-05: next start rebuilds the cache (the recipe runs when the id differs)
        Storage::DataBase::Instance().Save(Storage::BlobType::ShaderProfile, "driver_uuid", std::vector<u8>(16, 0));
        std::printf("Pipeline cache: %u damaged files skipped; the cache is rebuilt at the next start\n", damaged_files);
    }
    Storage::DataBase::Instance().FinishPreload();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - warmup_start).count();
    std::printf("Pipeline cache: startup warmup completed; loaded %u/%u pipelines in %lld ms\n",
                num_pipelines, num_total_pipelines, static_cast<long long>(elapsed));
    std::fflush(stdout);
}

void PipelineCache::Sync() {
    Storage::DataBase::Instance().Close();
}

} // namespace Vulkan

namespace Shader {

void Info::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer info{ar};

    info.Write(this, sizeof(InfoPersistent));
    info.Write(flattened_ud_buf);
    srt_info.Serialize(ar);
}

bool Info::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader info{ar};

    info.Read(this, sizeof(Shader::InfoPersistent));
    info.Read(flattened_ud_buf);

    return srt_info.Deserialize(ar);
}

void Gcn::FetchShaderData::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer fetch{ar};
    ar.Grow(6 + attributes.size() * sizeof(VertexAttribute));

    fetch.Write(size);
    fetch.Write(vertex_offset_sgpr);
    fetch.Write(instance_offset_sgpr);
    fetch.Write(attributes);
}

bool Gcn::FetchShaderData::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader fetch{ar};

    fetch.Read(size);
    fetch.Read(vertex_offset_sgpr);
    fetch.Read(instance_offset_sgpr);
    fetch.Read(attributes);

    return true;
}

void PersistentSrtInfo::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer srt{ar};

    srt.Write(this, sizeof(*this));
    if (walker_func_size) {
        srt.Write(reinterpret_cast<void*>(walker_func), walker_func_size);
    }
}

bool PersistentSrtInfo::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader srt{ar};

    srt.Read(this, sizeof(*this));
    walker_func = nullptr;

    if (walker_func_size) {
        if (!xs_recipe_decoding) walker_func = RegisterWalkerCode(ar.CurrPtr(), walker_func_size);
        ar.Advance(walker_func_size);
    }

    return true;
}

void StageSpecialization::Serialize(Serialization::Archive& ar) const {
    Serialization::Writer spec{ar};

    spec.Write(start);
    spec.Write(runtime_info);

    spec.Write(bitset.to_string());

    if (fetch_shader_data) {
        spec.Write(sizeof(*fetch_shader_data));
        fetch_shader_data->Serialize(ar);
    } else {
        spec.Write(size_t{0});
    }

    spec.Write(vs_attribs);
    spec.Write(buffers);
    spec.Write(images);
    spec.Write(fmasks);
    spec.Write(samplers);
}

bool StageSpecialization::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader spec{ar};

    spec.Read(start);
    spec.Read(runtime_info);

    std::string bits{};
    spec.Read(bits);
    bitset = std::bitset<MaxStageResources>(bits);

    u64 fetch_data_size{};
    spec.Read(fetch_data_size);

    if (fetch_data_size) {
        Gcn::FetchShaderData fetch_data;
        fetch_data.Deserialize(ar);
        fetch_shader_data = fetch_data;
    }

    spec.Read(vs_attribs);
    spec.Read(buffers);
    spec.Read(images);
    spec.Read(fmasks);
    spec.Read(samplers);

    return true;
}

} // namespace Shader
