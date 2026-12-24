# Minecraft: Story Mode (CUSA06409)

The European base game at version 1.00 uses the shared CUSA02343 runtime with the source files in this directory taking precedence. The CMake target builds a separate DLL for Story Mode. The other titles keep their existing implementations.

The host checks the prepared game image before writing it. User saves, driver settings and shader caches live in the title folder. The shader emitter omits unused clip-plane resources when clipping is disabled. A separate cache version prevents loading older shaders with those resources.

See [Runtime builds](../../docs/RUNTIMES.md), [third-party notices](../../THIRD_PARTY_NOTICES.md) and the [shared engine licenses](../CUSA02343/licenses/). No game files are included.
