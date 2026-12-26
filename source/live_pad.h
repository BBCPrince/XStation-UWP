// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "uwp_host.h"
#include <winrt/Windows.Gaming.Input.h>
#include <algorithm>
#include <cmath>

namespace XsPad {
using namespace winrt::Windows::Gaming::Input;

inline BbUwpPad Neutral() noexcept { return {0,128,128,128,128,0,0,1,0}; }

inline BbUwpPad Map(const GamepadReading& reading) noexcept {
    auto next = Neutral();
    const auto map = [&](GamepadButtons button, uint32_t ps4) { if ((reading.Buttons & button) != GamepadButtons::None) next.buttons |= ps4; };

    map(GamepadButtons::A,0x4000); map(GamepadButtons::B,0x2000); map(GamepadButtons::X,0x8000); map(GamepadButtons::Y,0x1000);

    map(GamepadButtons::Menu,8); map(GamepadButtons::View,0x100000);

    map(GamepadButtons::LeftShoulder,0x400); map(GamepadButtons::RightShoulder,0x800);

    map(GamepadButtons::LeftThumbstick,2); map(GamepadButtons::RightThumbstick,4);

    map(GamepadButtons::DPadUp,16); map(GamepadButtons::DPadRight,32); map(GamepadButtons::DPadDown,64); map(GamepadButtons::DPadLeft,128);

    const auto axis = [](double value) { return static_cast<uint8_t>(std::clamp(std::lround(128 + value * 127),0L,255L)); };

    next.left_x=axis(reading.LeftThumbstickX); next.left_y=axis(-reading.LeftThumbstickY);

    next.right_x=axis(reading.RightThumbstickX); next.right_y=axis(-reading.RightThumbstickY);

    next.l2=static_cast<uint8_t>(reading.LeftTrigger*255); next.r2=static_cast<uint8_t>(reading.RightTrigger*255);

    if (next.l2 > 128) next.buttons|=0x100;

    if (next.r2 > 128) next.buttons|=0x200;
    return next;
}

// Copy the controller handle on the UI thread. Read its live state on demand.
// A disconnect between discovery and sampling must not replay a held button.
inline bool Read(const IGamepad& device, BbUwpPad& out) noexcept {
    GamepadReading reading{};
    out = Neutral();
    if (!device) return false;
    auto* abi = static_cast<winrt::impl::abi_t<IGamepad>*>(winrt::get_abi(device));
    if (abi->GetCurrentReading(winrt::put_abi(reading)) < 0) return false;
    out = Map(reading);
    return true;
}
} // namespace XsPad
