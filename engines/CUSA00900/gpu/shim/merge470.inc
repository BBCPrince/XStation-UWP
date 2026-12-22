// SPDX-License-Identifier: GPL-2.0-or-later
struct DecodeScope470 {
    bool throws = g_cache_load_throws, decoding = xs_recipe_decoding;
    DecodeScope470(){ g_cache_load_throws=true; xs_recipe_decoding=true; }
    ~DecodeScope470(){ g_cache_load_throws=throws; xs_recipe_decoding=decoding; }
};

static u64 word470(const std::vector<u8>& v, size_t pos) {
    u64 x=0;
    if(pos+8<=v.size())std::memcpy(&x,v.data()+pos,8);
    return x;
}

struct Recipes470 {
    struct Variant {
        Shader::Info info{};
        Shader::StageSpecialization spec{};
        size_t idx{};
        u64 hash{};
        Variant(){spec.info=&info;}
    };
    std::map<u64,std::vector<std::unique_ptr<Variant>>> variants;
    std::unordered_set<u64> used;
    std::unordered_set<std::string> keys;
    std::vector<RecipeFile> files;
    size_t rejected{}, remapped{}, duplicates{};
    void add(const std::vector<RecipeFile>& incoming) {
        DecodeScope470 scope;
        std::map<u64,u64> map;
        for (const auto& f:incoming) {
            if (!f.name.ends_with(".meta")) continue;
            try {
                const auto old=word470(f.data,8);
                if (!old || f.data.size()<6400 || f.name!=fmt::format("{:#018x}.meta",old)) {++rejected;continue;}
                auto v=std::make_unique<Variant>();
                std::optional<Shader::Gcn::FetchShaderData> fetch;
                Serialization::Archive ar{std::vector<u8>(f.data)};
                const auto* begin=ar.CurrPtr();
                if (!LoadShaderMeta(ar,v->info,fetch,v->spec,v->idx) || v->idx>=512 ||
                    HashCombine(v->info.pgm_hash,v->idx)!=old) {++rejected;continue;}
                auto& group=variants[v->info.pgm_hash];
                auto same=std::ranges::find_if(group,[&](const auto& w){
                    return w->spec==v->spec && v->spec==w->spec;
                });
                if(same!=group.end()) {
                    map[old]=(*same)->hash;
                    ++duplicates;
                    continue;
                }
                const auto end=size_t(ar.CurrPtr()-begin);
                const auto len=v->info.srt_info.walker_func_size;
                if(end>f.data.size() || len>end || end-len<sizeof(Shader::PersistentSrtInfo)){++rejected;continue;}
                const size_t start=end-len-sizeof(Shader::PersistentSrtInfo);
                auto bytes=f.data;
                std::memset(bytes.data()+start,0,16);
                bytes.erase(bytes.begin()+end-len,bytes.begin()+end);
                size_t idx=v->idx;
                while(idx<512 && used.contains(HashCombine(v->info.pgm_hash,idx)))++idx;
                if(idx>=512){++rejected;continue;}
                if(idx!=v->idx)++remapped;
                v->idx=idx;
                v->hash=HashCombine(v->info.pgm_hash,idx);
                std::memcpy(bytes.data()+8,&v->hash,8);
                std::memcpy(bytes.data()+16,&idx,8);
                used.insert(v->hash);
                map[old]=v->hash;
                files.push_back({fmt::format("{:#018x}.meta",v->hash),std::move(bytes)});
                group.push_back(std::move(v));
            } catch(const std::exception&){ ++rejected; }
        }
        for(const auto& f:incoming) {
            if(!f.name.ends_with(".key")) continue;
            const bool graphics=f.name.starts_with("g_");
            auto bytes=f.data;
            if(word470(bytes,0)!=(graphics?9ull:0x100000009ull) ||
               (graphics ? (bytes.size()!=1832 && bytes.size()!=3864) : bytes.size()!=16)) {++rejected;continue;}
            const auto name=[&]{
                return graphics?fmt::format("g_{:#018x}.key",u64(XXH3_64bits(bytes.data()+8,sizeof(GraphicsPipelineKey)))):
                                fmt::format("c_{:#018x}.key",word470(bytes,8));
            };
            if(name()!=f.name){++rejected;continue;}
            bool ok=true;
            for(size_t i=0;i<(graphics?MaxShaderStages:1);++i){
                u64 old=word470(bytes,8+i*8);
                if(!old) continue;
                if(!map.contains(old)){ok=false;break;}
                std::memcpy(bytes.data()+8+i*8,&map.at(old),8);
            }
            if(!ok){++rejected;continue;}
            const auto n=name();
            if(keys.insert(n).second)files.push_back({n,std::move(bytes)});
        }
    }
};
