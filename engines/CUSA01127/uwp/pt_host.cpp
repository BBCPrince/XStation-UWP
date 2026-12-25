// SPDX-License-Identifier: GPL-3.0-or-later
// Hallway Engine by LoreanXavier, modified for XStation UWP.
#include "pt_host.h"
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <xinput.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <fstream>
#include <array>
#include <string>
#include <vector>
using namespace winrt;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::UI::Core;
namespace fs=std::filesystem;
static CoreWindow window{nullptr};
static fs::path base,local,selectedData;
static bool active=true,finished=false;
static SDL_Joystick* pad=nullptr;
static std::array<bool,256> keys{};
static void note(std::string msg){std::ofstream(local/"host.log",std::ios::app)<<GetTickCount64()<<" "<<msg<<"\n";}
#include "pt_stats.h"
extern "C" IUnknown* pt_window(){return reinterpret_cast<IUnknown*>(get_abi(window));}
std::filesystem::path pt_local(){return local;}
bool pt_active(){return active;}
void pt_ready(){
 SDL_VirtualJoystickDesc desc;
 SDL_INIT_INTERFACE(&desc);
 desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
 desc.name="XStation Xbox Controller";
 desc.naxes=SDL_GAMEPAD_AXIS_COUNT; desc.axis_mask=(1u<<desc.naxes)-1;
 desc.nbuttons=15; desc.button_mask=(1u<<desc.nbuttons)-1;
 auto id=SDL_AttachVirtualJoystick(&desc);
 pad=id?SDL_OpenJoystick(id):nullptr;
 note(std::string("Controller ")+(pad?"attached":SDL_GetError()));
}
void pt_events(){
 window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
 if(finished){SDL_Event ev{};ev.type=SDL_EVENT_QUIT; SDL_PushEvent(&ev);return;}
 if(!pad)return;
 XINPUT_STATE state{};
 if(active)for(unsigned i=0;i<4;i++)if(XInputGetState(i,&state)==ERROR_SUCCESS)break;
 auto& g=state.Gamepad;
 const WORD buttons[]={XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_B,XINPUT_GAMEPAD_X,XINPUT_GAMEPAD_Y,XINPUT_GAMEPAD_BACK,0,XINPUT_GAMEPAD_START,XINPUT_GAMEPAD_LEFT_THUMB,XINPUT_GAMEPAD_RIGHT_THUMB,XINPUT_GAMEPAD_LEFT_SHOULDER,XINPUT_GAMEPAD_RIGHT_SHOULDER,XINPUT_GAMEPAD_DPAD_UP,XINPUT_GAMEPAD_DPAD_DOWN,XINPUT_GAMEPAD_DPAD_LEFT,XINPUT_GAMEPAD_DPAD_RIGHT};
 const int keyboard[]={VK_RETURN,VK_BACK,'X','Y',VK_TAB,0,VK_ESCAPE,'C','V','Q','R',VK_UP,VK_DOWN,VK_LEFT,VK_RIGHT};
 for(int i=0;i<15;i++) SDL_SetJoystickVirtualButton(pad,i,(g.wButtons&buttons[i]) || keys[keyboard[i]] || (i==0&&(keys['E']||keys[VK_SPACE])));
 int axes[]={g.sThumbLX,-int(g.sThumbLY),g.sThumbRX,-int(g.sThumbRY),g.bLeftTrigger*257-32768,g.bRightTrigger*257-32768};
 if(keys['A']||keys['D'])axes[0]=(keys['D']-keys['A'])*32767;
 if(keys['S']||keys['W'])axes[1]=(keys['S']-keys['W'])*32767;
 if(keys['J']||keys['L'])axes[2]=(keys['L']-keys['J'])*18000;
 if(keys['K']||keys['I'])axes[3]=(keys['K']-keys['I'])*18000;
 if(keys[VK_SHIFT])axes[5]=32767;
 for(int i=0;i<6;i++)SDL_SetJoystickVirtualAxis(pad,i,Sint16(axes[i]>32767?32767:axes[i]));
 SDL_UpdateJoysticks();
}
struct View:implements<View,IFrameworkViewSource,IFrameworkView>{
 IFrameworkView CreateView(){return *this;}
 void Initialize(CoreApplicationView const& v){
   if(local.empty())local=Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str();
   base=Windows::ApplicationModel::Package::Current().InstalledLocation().Path().c_str();
   note("Initialize");
   v.Activated([](auto const&,auto const&){window.Activate();});
 }
 void Load(hstring const&){}
 void SetWindow(CoreWindow const&w){
   window=w;
   w.Closed([](auto const&,auto const&){finished=true;});
   w.VisibilityChanged([](auto const&,auto const& e){active=e.Visible();if(!active)keys.fill(false);});
   w.KeyDown([](auto const&,auto const&e){unsigned n=unsigned(e.VirtualKey());if(n<256)keys[n]=true;e.Handled(true);});
   w.KeyUp([](auto const&,auto const&e){unsigned n=unsigned(e.VirtualKey());if(n<256)keys[n]=false;e.Handled(true);});
   SystemNavigationManager::GetForCurrentView().BackRequested([](auto const&,auto const&e){e.Handled(true);});
   using namespace Windows::UI::ViewManagement;

 }
 void Run(){
  try {
    window.Activate();
    pt_events();
    note("Activated");
    XStationStats telemetry;
    for (auto dir:{local,fs::path(LR"(D:\DevelopmentFiles)")}) {
      ULARGE_INTEGER avail{};
      if(GetDiskFreeSpaceExW(dir.c_str(),&avail,nullptr,nullptr)) note(dir.string()+" MiB free "+std::to_string(avail.QuadPart>>20));
      else note("space check failed "+std::to_string(GetLastError()));
    }
    if(selectedData.empty())fs::create_directories(local/L"GameData");
    auto data=selectedData.empty()?local/L"GameData":selectedData;
    if(selectedData.empty()&&!fs::exists(data/L"chunk1.psarc"))data=base/L"GameData";

    if(!fs::exists(data/L"chunk1.psarc")){note("Missing GameData");return;}
    auto ini=local/L"pt.ini";
    if(!fs::exists(ini))std::ofstream(ini)<<"[display]\nwidth = 1920\nheight = 1080\nfullscreen = 0\nvsync = 1\nfps_limit = 60\nrendering_api = d3d12\nrendering_api_asked = 1\n[network]\ncheck_updates = 0\ndiscord_presence = 0\n[upscaling]\nupscaler = off\n";
    fs::create_directories(local/"Saves");
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER,"dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"wasapi,dummy");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI,"0");
    SDL_SetHint("SDL_JOYSTICK_RAWINPUT","0");
    SDL_SetHint("SDL_JOYSTICK_DIRECTINPUT","0");
    SDL_SetHint("SDL_JOYSTICK_XINPUT","0");
    SDL_SetHint("SDL_JOYSTICK_WGI","0");
    SDL_SetHint("SDL_JOYSTICK_GAMEINPUT","0");
    SDL_SetHint("SDL_JOYSTICK_THREAD","0");
    std::vector<std::string> a={(base/L"PT.exe").string(),"--game",data.string(),"--backend","d3d12","--no-mods","--no-update-check","--no-vr","--settings",ini.string(),"--save-dir",(local/L"Saves").string(),"--log",(local/L"pt.log").string()};
    std::vector<char*> args; for(auto& x:a)args.push_back(x.data());args.push_back(nullptr);
    note("Start engine");
    int rc=pt_main(int(a.size()),args.data());note("Exit "+std::to_string(rc));
  }catch(hresult_error const&e){note(to_string(e.message()));}catch(std::exception const&e){note(e.what());}
 }
 void Uninitialize(){window=nullptr;}
};
#ifdef PT_XSTATION_DLL
extern "C" __declspec(dllexport) int PtRun(const wchar_t* profile,const wchar_t* archives){
 local=profile;
 selectedData=archives;
#else
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int){
 init_apartment(apartment_type::multi_threaded);
#endif
 CoreApplication::Run(make<View>());
 return 0;
}
