// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// XStation 0.1.4.429/430: switches read once from the game-user folder.
//   xs-queue429.txt   '2' = ask the driver for two graphics queues.  Dozen then presents from a queue
//                           of its own, so the screen-refresh wait of a present no longer holds back
//                           the game's own GPU work.
//                     '3' = as '2', and the next frame is not handed over until the last presented
//                           one has been copied into the screen buffer (pace430.h), so presented
//                           frames do not pile up in front of the screen.
//                     '4' = as '3', but one more presented frame may wait in front of the screen.
//                     '1' = one queue as before, only measure when presented frames reach the
//                           screen buffer (diagnostic).
//                     Absent or anything else = one queue, nothing measured, as 0.1.4.424.
//   xs-present429.txt 'm' / 'i' / 'f' = present mode mailbox / immediate / fifo (diagnostic).
//   xs-prio431.txt    'n' = with two queues, ask for normal priority for the game's queues.  The queue
//                           the driver presents from has normal priority; the game's has high
//                           priority by default, so the copy to the screen buffer waits behind it.
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Queue429 {
inline bool Native60() {
    const char* v=std::getenv("BB_XS_NATIVE_60");
    return v && v[0]=='1' && v[1]==0;
}
inline int Read(const char* name, int fallback=0) {
    const char* dir = std::getenv("BB_GPU_USER_DIR");
    if (!dir || !*dir) return 0;
    std::FILE* f = std::fopen((std::string{dir} + "\\" + name).c_str(), "rb");
    if (!f) return fallback;
    const int c = std::fgetc(f);
    std::fclose(f);
    return c < 0 ? 0 : c;
}
inline int Mode() {
    static const int value = Read("xs-queue429.txt", Native60() ? '2' : 0);
    return value;
}
inline bool Two() {
    return Mode() == '2' || Mode() == '3' || Mode() == '4';
}
inline bool Probe() {
    return Mode() >= '1' && Mode() <= '4';
}
inline bool Pace() {
    return Mode() == '3' || Mode() == '4';
}
// How many presented frames may be on their way to the screen buffer when the next one is handed over.
inline unsigned long long Ahead() {
    return Mode() == '4' ? 1 : 0;
}
// xs-pace-log.txt '1': log every presented frame's arrival in the screen buffer (diagnostic).
inline bool Detail() {
    static const bool value = Read("xs-pace-log.txt") == '1';
    return value;
}
inline bool Normal() {
    static const bool value = Read("xs-prio431.txt", Native60() ? 'n' : 0) == 'n';
    return Two() && value;
}
inline int Present() {
    static const int value = Read("xs-present429.txt");
    return value;
}
} // namespace Queue429
