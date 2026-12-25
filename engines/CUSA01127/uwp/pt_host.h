// SPDX-License-Identifier: GPL-3.0-or-later
// Hallway Engine by LoreanXavier, modified for XStation UWP.
#pragma once
#include <filesystem>
std::filesystem::path pt_local();
bool pt_active();
void pt_events();
void pt_ready();
int pt_main(int,char**);
