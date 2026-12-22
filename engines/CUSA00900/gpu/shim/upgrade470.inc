namespace {
namespace fs470=std::filesystem;
using Path470=fs470::path;

static bool cacheFile470(const std::string& n) {
    bool key=n.size()==24 && (n.starts_with("g_0x")||n.starts_with("c_0x")) && n.ends_with(".key");
    if(!key && !(n.size()==23 && n.starts_with("0x") && n.ends_with(".meta"))) return false;
    for(unsigned i=key?4:2,j=i+16;i<j;++i)if(!std::isxdigit((unsigned char)n[i]))return false;
    return true;
}

static void loadLearned470(Recipes470& merged, const Path470& dir) {
    if(!fs470::is_directory(dir))return;
    std::vector<RecipeFile> learned;
    for(const auto& item:fs470::directory_iterator(dir)) {
        auto n=item.path().filename().string();
        if(!cacheFile470(n) || !item.is_regular_file() || item.is_symlink())continue;
        if(item.file_size()>1024*1024 || item.file_size()<16){++merged.rejected;continue;}
        auto bytes=RecipeReadFile(item.path());
        if(bytes.size()!=item.file_size())throw std::runtime_error("read failed");
        learned.push_back({n,std::move(bytes)});
    }
    std::ranges::sort(learned,{},&RecipeFile::name);
    merged.add(learned);
}

static bool migrate470(const Path470& recipe,const Path470& app0,const Path470& dir,
                       const Shader::Profile& profile,const std::vector<u8>& uuid) {
    namespace fs=std::filesystem;
    auto previous=dir;previous+=".previous470";
    auto next=dir;next+=".staging470";
    if(!fs::exists(dir) && fs::exists(previous))fs::rename(previous,dir);
    const auto raw=RecipeReadFile(recipe);
    if(raw.empty())return false;
    const auto digest=XXH3_64bits(raw.data(),raw.size());
    const auto marker="recipe-470.ready";
    auto saved=RecipeReadFile(dir/"profile.bin");
    Shader::Profile old{};
    if(saved.size()==sizeof(old))std::memcpy(&old,saved.data(),sizeof(old));
    const auto stamp=RecipeReadFile(dir/marker);
    if(saved.size()==sizeof(old) && old==profile && RecipeReadFile(dir/"driver_uuid.bin")==uuid &&
       stamp.size()==8 && word470(stamp,0)==digest) {
        std::printf("XsRecipe470 cache current\n");return true;
    }
    std::vector<std::string> sources;
    std::vector<RecipeFile> package;
    if(!RecipeParse(raw,sources,package))return false;
    Recipes470 merged;
    merged.add(package);
    if(merged.rejected || merged.keys.empty())return false;
    const size_t packaged=merged.keys.size();
    loadLearned470(merged,dir);
    std::printf("XsRecipe470 package=%zu merged=%zu variants=%zu remapped=%zu skipped=%zu\n",
                packaged,merged.keys.size(),merged.used.size(),merged.remapped,merged.rejected);
    std::fflush(stdout);
    // Only rotate our own staging and recovery directories. The live cache is
    // kept intact until every required translation has been written.
    auto clearOwned=[&](const Path470& p) {
        if(!fs::exists(p))return;
        if(fs::is_symlink(p)||!fs::is_regular_file(p/".xs470-owned"))throw std::runtime_error("unowned directory");
        fs::remove_all(p);
    };
    clearOwned(next);
    fs::create_directories(next);
    if(!RecipeWriteFile(next/".xs470-owned","1",1))return false;
    const auto r=RecipeExpandFiles(sources,merged.files,app0,next,profile,4);
    std::printf("XsRecipe470 rebuilt=%llu keys=%llu failed=%llu missing=%llu unreadable=%llu\n",
          (unsigned long long)r.written,(unsigned long long)r.keys,(unsigned long long)r.failed,
          (unsigned long long)r.no_code,(unsigned long long)r.unreadable);
    std::fflush(stdout);
    if(r.written!=merged.used.size() || r.keys!=merged.keys.size() || r.failed || r.no_code || r.unreadable)return false;
    if(!RecipeWriteFile(next/"profile.bin",&profile,sizeof(profile)) ||
       !RecipeWriteFile(next/"driver_uuid.bin",uuid.data(),uuid.size()) ||
       !RecipeWriteFile(next/marker,&digest,sizeof(digest)))return false;
    const bool had=fs::exists(dir);
    if(had) {
        if(!RecipeWriteFile(dir/".xs470-owned","1",1))return false;
        clearOwned(previous);
        fs::rename(dir,previous);
    }
    std::error_code ec;
    fs::rename(next,dir,ec);
    if(ec) {
        if(had)fs::rename(previous,dir);
        return false;
    }
    return true;
}
}
static bool RecipeColdStart(const Instance& instance,const Shader::Profile& profile) {
    if(!EmulatorSettings.IsPipelineCacheEnabled() || EmulatorSettings.IsPipelineCacheArchived())return true;
    const char* recipe=std::getenv("BB_SHADER_RECIPE");
    const char* app0=std::getenv("BB_APP0_DIR");
    if(!recipe||!*recipe||std::string_view(recipe)=="0"||!app0||!*app0)return true;
    try {
        const auto uuid=BB_CACHE_ID(instance,sizeof(Shader::Profile));
        if(migrate470(recipe,app0,BbPipelineCacheDir(),profile,{uuid.begin(),uuid.end()}))return true;
    } catch(const std::exception& ex){std::fprintf(stderr,"XsRecipe470 %s\n",ex.what());}
    std::fprintf(stderr,"XsRecipe470 migration incomplete, retaining previous files\n");
    return false;
}
#ifdef XS_MERGE_TOOL
extern "C" __declspec(dllexport) int xs470merge(const char* first,const char* second,const char* output) {
    Recipes470 merged;
    for(auto file:{first,second}) {
        std::vector<std::string> sources;
        std::vector<RecipeFile> in;
        if(!RecipeParse(RecipeReadFile(file),sources,in))return 2;
        merged.add(in);
        std::printf("XsRecipe470 keys=%zu shaders=%zu remaps=%zu duplicates=%zu rejected=%zu\n",
             merged.keys.size(),merged.used.size(),merged.remapped,merged.duplicates,merged.rejected);
        std::fflush(stdout);
    }
    for(const auto& f:merged.files)if(!RecipeWriteFile(Path470(output)/f.name,f.data.data(),f.data.size()))return 3;
    return merged.rejected?1:0;
}
extern "C" __declspec(dllexport) int xs470migrate(const char* recipe,const char* app,const char* output,const char* src) {
    auto data=RecipeReadFile(Path470(src)/"profile.bin");
    Shader::Profile profile{};
    if(data.size()!=sizeof(profile))return 3;
    std::memcpy(&profile,data.data(),sizeof(profile));
    return migrate470(recipe,app,output,profile,RecipeReadFile(Path470(src)/"driver_uuid.bin"))?0:1;
}
#endif
#ifdef XS_MERGE_TOOL
#include "layout446.h"
extern "C" __declspec(dllexport) int xs470layout(const char* dest) {
    DecodeScope470 scope;
    const Path470 dir(dest);
    Recipes470 checked;
    loadLearned470(checked,dir);
    size_t stages{},bad{};
    std::map<u64, Recipes470::Variant*> table;
    for(auto& [p,list]:checked.variants) for(auto& item:list)table[item->hash]=item.get();
    for(const auto& f:checked.files) {
        if(!f.name.ends_with(".key"))continue;
        u32 start=0;
        for(size_t i=0;i<(f.name.starts_with("g_")?MaxShaderStages:1);++i) {
            auto hash=word470(f.data,8+i*8);
            if(!hash)continue;
            auto& v=*table.at(hash);
            const auto& info=v.info;
            auto data=RecipeReadFile(dir/fmt::format("{:#018x}_{}.spv",info.pgm_hash,v.idx));
            u32 end=start+u32(info.buffers.size()+info.samplers.size());
            for (const auto& im:info.images)end+=im.NumBindings(info);
            auto valid=[&](u32 b) {
                if(b<start||b>=end)return false;
                u32 pos=start+u32(info.buffers.size());
                if(b<pos)return true;
                for(const auto& im:info.images){
                    if(b==pos)return true;
                    pos+=im.NumBindings(info);
                }
                return b>=pos;
            };
            if ((end!=start && v.spec.start.unified!=start) || data.size()%4 ||
                !Warm446::accepts(std::span<const u32>{reinterpret_cast<const u32*>(data.data()),data.size()/4},valid)){
                std::printf("invalid %s stage %zu start %u..%u saved %u\n",f.name.c_str(),i,start,end,v.spec.start.unified);
                ++bad;
            }
            start=end;
            ++stages;
        }
    }
    std::printf("layouts: keys=%zu shaders=%zu stages=%zu bad=%zu rejected=%zu\n",checked.keys.size(),checked.used.size(),stages,bad,checked.rejected);
    std::fflush(stdout);
    return int(bad+checked.rejected);
}
#endif
