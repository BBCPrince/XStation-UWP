# P.T. for XStation UWP

[Built on Hallway Engine by LoreanXavier](https://github.com/LoreanXavier/pt-pc)

This is a modified Xbox UWP integration of [P.T. PC Port 1.1.3](https://github.com/LoreanXavier/pt-pc/tree/27513ca89b9d1c2c88c9ea72e4d3c196d4cbb1b2), copyright © 2026 LoreanXavier. The code uses [GPL v3 or later](LICENSE) with the upstream [additional terms](ADDITIONAL-TERMS.md). See [NOTICE](NOTICE) and [XStation changes](XStation-NOTICE.txt). The separate [LibOrbisPkg](https://github.com/maxton/LibOrbisPkg/tree/643477263b2644e0803e0f58b8726ea4e3f3b7d4) importer uses [LGPL v3 or later](LICENSE-LibOrbisPkg.txt).

XStation adapts the application entry point, CoreWindow swap chain, Direct3D 12 feature level, controller, user data paths, in-game credits and FPS/memory overlay. The dashboard accepts the tested US CUSA01127 v1.00 package and checks the extracted files. Game data belongs to Konami and is excluded.

## Build the runtime

Use x64 Developer PowerShell for Visual Studio 2022 with the Windows SDK, clang-cl, CMake, Ninja, Python 3, Git, Vulkan SDK, .NET 10 SDK and Native AOT installed. Start in this directory, preferably under a short path without spaces. Use a fresh build directory. The P.T. build is separate from the Mesa runtime build.

The commands below retrieve the exact upstream sources. The UWP build helper compiles the changed translation units separately and links those objects before the static libraries. Upstream files remain unchanged.

~~~powershell
git clone https://github.com/LoreanXavier/pt-pc.git upstream/pt-pc-src
git -C upstream/pt-pc-src checkout --detach 27513ca89b9d1c2c88c9ea72e4d3c196d4cbb1b2
git clone https://github.com/maxton/LibOrbisPkg.git upstream/liborbis
git -C upstream/liborbis checkout --detach 643477263b2644e0803e0f58b8726ea4e3f3b7d4
cmake -G Ninja -S upstream/pt-pc-src -B builds/pt-local -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DPT_UPSCALER_POLICY_WINDOWS=OFF -DPT_UPSCALERS=OFF -DPT_STREAMLINE=OFF -DPT_OPENXR=OFF
cmake --build builds/pt-local --target pt
python uwp/build.py --dll
python uwp/sm64.py
~~~

## Build the importer

The upstream extractor helper prepares LibOrbisPkg for .NET 10 and applies its PFSC and memory-mapped read corrections. The XStation wrapper exports PtCopyGame and checks the input and output hashes. Rebuild with the library source of your choice by changing LibOrbisSource.

~~~powershell
python upstream/pt-pc-src/tools/ci/publish_extractor.py --liborbis upstream/liborbis --rid win-x64 --out builds/extractor
dotnet publish uwp/PtImport/PtImport.csproj -c Release -r win-x64 "-p:PortRoot=$PWD/upstream/pt-pc-src" "-p:LibOrbisSource=$PWD/builds/extractor-liborbis-src" -o uwp/bin
~~~

## Package layout

Place uwp/bin/PTGame.dll in Engines/CUSA01127 and uwp/bin/PtImport.dll in the root of the package. Copy fonts, licenses and extras.pak from builds/pt-local. Under shaders, use the 86 DXIL files from uwp/shaders alongside their matching .dxil.json files and the .spv files from builds/pt-local/shaders. Preserve the other games' files. Include LICENSE, NOTICE and ADDITIONAL-TERMS.md with the PT- prefix, XStation-NOTICE.txt with the PT- prefix, and LICENSE-LibOrbisPkg.txt in licenses. Sign the resulting package using your own development certificate.
