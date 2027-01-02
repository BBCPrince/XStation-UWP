# Bloodborne online co-op

This is the source of the online co-op in XStation's Bloodborne engine. It is a changed version of
[Yharnam Together: Bloodborne Seamless Co-op (BBSC) v1.5.0](https://github.com/Amanises-Yharnam-Together/BBSC-Yharnam-Together)
by Yharnam Together (Kaniel), AMANISES (CLS_AMG) and Supermedo, under the GNU GPL, version 2 or later.
Full credits: [licenses/COOP-CREDITS.txt](licenses/COOP-CREDITS.txt). This is not an official version of the mod.

## What is here

- `mod-changes/`: the mod's files that XStation changed, at their paths in the mod. Every other file comes unchanged from
  [commit 0bb87c1b80ca2dfc01d75931cc3cb55873c057e2](https://github.com/Amanises-Yharnam-Together/BBSC-Yharnam-Together/tree/0bb87c1b80ca2dfc01d75931cc3cb55873c057e2).
- `xs_team.cpp`, `font/`: XStation's own co-op menu (friends, parties, blocking). `xs_coop.cpp`: what the loader still calls.
- `sources.txt`: the files that go into the co-op library. `generated/` are made with `protoc` from the mod's `.proto` files.
- `licenses/`: the licenses of the mod's projects and of the libraries the co-op part uses.
- The loader's side is in `../src` (`bbcoop.h`, `probe.c`, `runtime_*.c`), the app's side in `/source` (`coop_online.*`, `coop_host.h`, `coop_events.inc`).

## Build

1. Get the mod at the commit above and copy `mod-changes/*` over it.
2. Generate the protobuf files with `protoc --cpp_out`.
3. Compile the files of `sources.txt`, `xs_coop.cpp`, `xs_team.cpp` and `bbport/gpu/third_party/wepoll/wepoll.c` with MSYS2 CLANG64 into `libcoop.a`. Flags: `-std=gnu++23 -O3 -DNDEBUG -DNOMINMAX
   -DWIN32_LEAN_AND_MEAN -DBOOST_ASIO_STANDALONE -DCPPHTTPLIB_OPENSSL_SUPPORT -DCPPHTTPLIB_ZLIB_SUPPORT
   -DCPPHTTPLIB_DISABLE_WINDOWS_AUTOMATIC_ROOT_CERTIFICATES_UPDATE -DMINIUPNP_STATICLIB -DPROTOBUF_USE_DLLS
   -DEmulatorSettingsImpl=CoopEmulatorSettings -DMemoryManager=CoopMemoryManager -DBLOODBORNE_PARTY_DEATH_ALWAYS=1
   -DBLOODBORNE_PARTY_HUD=1 -DBLOODBORNE_NATIVE_PORT=1`, with the mod's `bbport/gpu/shim/bb_win_compat.h` and
   `../gpu/mingw_libcxx_compat.h` included first. Define `BB_SCM_REV` as a text in `bbcoop_revision.h`.
4. Link the engine as in [the runtime guide](../../../docs/RUNTIMES.md) with `libcoop.a` in place of `bbnet`, plus OpenSSL, zlib, protobuf, Abseil and MiniUPnPc.
