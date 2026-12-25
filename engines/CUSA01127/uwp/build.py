# SPDX-License-Identifier: GPL-3.0-or-later
# Hallway Engine by LoreanXavier, modified for XStation UWP.
from pathlib import Path
import subprocess as sp, json, sys, shutil, re, concurrent.futures as cf, os
r=Path(__file__).resolve().parents[1]
b=r/'builds/pt-local'
u=r/'uwp'
out=u/'obj'
out.mkdir(exist_ok=True)
(u/'bin').mkdir(exist_ok=True)
stage=u/'XboxLayout'
stage.mkdir(exist_ok=True)
db=json.loads((b/'compile_commands.json').read_text())
def patch(name,pairs):
    a=next(x for x in db if Path(x['file']).name==name and not 'tests' in x['file'])
    path=Path(a['file'])
    s=path.read_text('utf-8')
    for orig,new in pairs:
        if orig not in s: raise RuntimeError((name,orig))
        s=s.replace(orig,new)
    if name=='main.cpp':
        start=s.index('        pt::platform::UserDataReport user_data =')
        end=s.index('    pt::LogInfo("pt-port version',start)
        s=s[:start]+"""        // UWP has a fresh sandbox and no desktop profile migration.
        auto root = pt_local();
        if(!std::filesystem::is_directory(root) || !std::filesystem::is_directory(root/"Saves")) return 1;
    }
"""+s[end:]
    if name=='game_ui.cpp':
        start=s.index('    const float pitch =',s.index('void GameUi::DrawFpsCounter('))
        end=s.index('void GameUi::ShowUpdateNotice',start)
        s=s[:start]+(u/'pt_hud.inc').read_text()+'\n'+s[end:]
    overlay=out/name
    if not overlay.exists() or overlay.read_text('utf-8')!=s:overlay.write_text(s,encoding='utf-8')
    return a,overlay
def compile_one(item):
    a,file=item
    name=file.name
    obj=out/(name+'.obj')
    if obj.exists() and obj.stat().st_mtime>max(file.stat().st_mtime,(u/'pt_host.h').stat().st_mtime,(u/'pt_stats.h').stat().st_mtime if name in ('pt_host.cpp','pt_join.cpp') else 0):return obj
    cmd=a['command'].split(' /Fo')[0]
    cmd+=' /I'+str(Path(a['file']).parent)+' /I'+str(u)+' /Fo'+str(obj)+' -c -- '+str(file)
    with open(out/(name+'.log'),'w') as f:
        z=sp.run(cmd,cwd=b,stdout=f,stderr=sp.STDOUT)
    if z.returncode:
        print(name, (out/(name+'.log')).read_text(errors='replace')[-1800:])
        raise RuntimeError(name)
    return obj
main=patch('main.cpp',[
('#include <SDL3/SDL_main.h>','#include "pt_host.h"'),
('PT_D3D12_AGILITY_EXPORTS()',''),
('int main(int argc, char** argv) {','int pt_main(int argc, char** argv) {'),
('return pt::ExecutableDir() / "data";','return pt_local();'),
('if (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) return true;', 'return pt_active();'),
('(SDL_GetWindowFlags(app.window) & SDL_WINDOW_INPUT_FOCUS) != 0','pt_active()'),
('while (SDL_PollEvent(&event)) {','pt_events(); while (SDL_PollEvent(&event)) {'),
('pt::os::ClearWindow(WindowHandle(app.window));',''),
('pt::os::ActivateWindow(WindowHandle(app.window))','true'),
('.background = !options.headless && !options.virtual_pads,','.background = false,'),
('pt::OfferCrashUpload(g_output_dir.empty() ? std::filesystem::path(".") : g_output_dir, std::string(pt::update::CurrentVersion()), true);',''),
('SDL_ShowWindow(app.window);','SDL_ShowWindow(app.window); pt_ready();'),
('SDL_Init(options.headless ? 0 : SDL_INIT_VIDEO)','SDL_Init(options.headless ? 0 : SDL_INIT_VIDEO)')
])
dll_mode="--dll" in sys.argv
host=u/'pt_host.cpp'
if dll_mode:
    src='#define PT_XSTATION_DLL 1\n'+host.read_text()
    host=out/'pt_join.cpp'
    if not host.exists() or host.read_text()!=src:host.write_text(src)
jobs=[main,(main[0],host),
patch('port_credits.cpp',[
('{"P.T. PC Port", "pc_credits_by", "", "pc_credits_engine"}, true, 1.4f',
 '{"P.T. PC Port", "pc_credits_by", "", "Built on Hallway Engine by LoreanXavier", "https://github.com/LoreanXavier/pt-pc", "Modified for XStation UWP"}, true, 1.1f')]),
patch('game_ui.cpp',[
('void GameUi::DrawFpsCounter(', 'extern "C" uint64_t xs_memory_mib() noexcept;\nextern "C" int xs_fps() noexcept;\nvoid GameUi::DrawFpsCounter('),
('if (!font || canvas.scale <= 0.0f || fps_rendered_ <= 0) return;', 'if (!font || canvas.scale <= 0.0f) return;'),
('if (fps_shown_ && !menu_.IsOpen() && !vr_hud_) {','if (!vr_hud_) {'),
('layers.push_back({kSpeedrunPriority, [&] { DrawFpsCounter','layers.push_back({32767, [&] { DrawFpsCounter')]),
patch('SDL_nullvideo.c',[('mode.w = 1024;', 'mode.w = 1920;'),('mode.h = 768;', 'mode.h = 1080;')]),
patch('SDL.c',[('if (!SDL_HelperWindowCreate()) {','if (false) { /* UWP uses the virtual pad, no desktop message window */')]),
patch('d3d12_device_impl.cpp',[('o.feature_level = D3D_FEATURE_LEVEL_12_0;', 'o.feature_level = D3D_FEATURE_LEVEL_11_0;'),
('D3D_SHADER_MODEL_6_6','D3D_SHADER_MODEL_6_4'),('shader model 6.6','shader model 6.4'),
('options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1','false'),('bridge_.LogPresentEnvironment(window);','')]),
patch('dxgi_presenter.cpp',[
('PresentResult DxgiPresenter::Present(', 'extern "C" void xs_present() noexcept;\nPresentResult DxgiPresenter::Present('),
('++presents_;','++presents_; if(hr==S_OK) xs_present();'),
('CreateSwapChainForHwnd(device_.Queue(), desc.window, &sc, nullptr, nullptr, &swapchain1)','CreateSwapChainForCoreWindow(device_.Queue(), pt_window(), &sc, nullptr, &swapchain1)'),
('device_.Factory()->MakeWindowAssociation(desc.window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);',''),
('const UINT flags = device_.TearingSupported() ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;', 'const UINT flags = 0;'),
('bool DxgiPresenter::GetBuffers','extern "C" IUnknown* pt_window();\nbool DxgiPresenter::GetBuffers')]),
patch('d3d12_device.cpp',[
('factory_.As(&factory6);','// Enumerate the UWP adapter directly.'),
('if ((d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || d.VendorId == 0x1414 ||\n                FAILED(create_device(candidate.Get(), options.feature_level, __uuidof(ID3D12Device), nullptr))) {','pt::LogInfo("UWP adapter {} vendor {:#x} device {:#x} flags {:#x}",i,d.VendorId,d.DeviceId,UINT(d.Flags)); if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {'),
('LoadLibraryW(L"d3d12.dll")','LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)'),('LoadLibraryW(L"dxgi.dll")','LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)')])]
with cf.ThreadPoolExecutor(6) as pool: objects=list(pool.map(compile_one,jobs))
ninja=(b/'build.ninja').read_text()
libs=ninja.split('build pt.exe:')[1].split('  LINK_LIBRARIES = ')[1].splitlines()[0].split()
link=['link.exe','/NOLOGO','/MACHINE:X64','/APPCONTAINER','/SUBSYSTEM:WINDOWS,10.00','/OPT:REF','/OPT:ICF','/INCREMENTAL:NO','/DEBUG:FULL','/PDB:'+str(out/'pt.pdb'),'/OUT:'+str(stage/'PT.exe'),'windowsapp.lib','runtimeobject.lib','xinputuap.lib','delayimp.lib']+objects+libs
for dll in ['setupapi','winhttp','dbghelp','imm32','usp10','winmm','d3dcompiler_47','version','shell32','gdi32','user32','dxgi']:link+=['/delayload:'+dll+'.dll']
if dll_mode:
    link[link.index('/OUT:'+str(stage/'PT.exe'))]='/OUT:'+str(u/'bin/PTGame.dll')
    link[link.index('/PDB:'+str(out/'pt.pdb'))]='/PDB:'+str(out/'pt_join.pdb')
    link+=['/DLL']
with open(out/'link.log','w') as f:z=sp.run(link,cwd=b,stdout=f,stderr=sp.STDOUT)
if z.returncode:
    print((out/'link.log').read_text(errors='replace')[-1900:]);sys.exit(z.returncode)
print('Linked',u/'bin/PTGame.dll' if dll_mode else stage/'PT.exe')
