# Game compatibility and performance

Last reviewed: **2026-12-25**. These are recorded **Xbox Series X Developer Mode** results, not general emulator compatibility claims. Version 0.1.4.25 addresses a TLOU startup buffer-arena assertion reported on Series S; a full Series S gameplay test is not established by these records. No complete campaign has been verified for any title.

**Build scope:** gameplay results below come from earlier installed development binaries. The source rebuild documented in [BUILD-VALIDATION.json](BUILD-VALIDATION.json) passed build/package checks, but has **not** been gameplay-tested. Rebuilding this repository does not guarantee the same results. God of War and Detroit's later development tests also differ from their packaged engine snapshots.

## Games tested

FPS describes the specified scene and settings. Loading, first-time shader compilation and heavier areas can be much slower. “In-game” means gameplay was reached; it does not mean the whole game is stable or runs at that rate.

| Game / title ID | Tested game version | Recorded status | Measured Xbox FPS | How far verified | Settings and limits |
| --- | --- | --- | --- | --- | --- |
| **P.T.** — `CUSA01127` (US) | **1.00** (demo) | Playable in the hallway | **60 FPS median**, 56.6 average at 1080p | Movement and audio checked on Xbox | Sampled presentation counter over about 46 seconds on .518. Peak sampled app memory was 2,501 MiB. Full playthrough unverified. |
| **Bloodborne** — `CUSA00900` | **1.09** | In-game | **59.45 FPS average** in 0.1.4.504 | Hunter’s Dream and Central Yharnam tested across builds | Series X, Native 60, 720p. The lowest two seconds averaged 51.2 FPS. Series S still needs testing with these memory settings. |
| **The Last of Us Remastered** — `CUSA00552` | **1.00** (base game) | In-game; limited checkpoints tested | **25–30** in the recorded XStation gameplay checks; later default check **29–30** | Menus, Continue into gameplay, pause menu and controls from saved checkpoints | 30 FPS cap, compact-memory/reduced-texture setup. The test notes do not identify a completed chapter or campaign milestone. These results do **not** establish 30 FPS in the demanding courtyard or every later area. |
| **Uncharted 1: Drake's Fortune**, within The Nathan Drake Collection — `CUSA02343` | **1.00** (base collection) | In-game; early areas tested | **30 capped** in later cache tests; early boat-deck test **58–59 average uncapped** | Early U1 jungle and boat-deck saves; movement and loading transitions | Memory/texture reductions and title-specific graphics workarounds. Uncapped 15-minute test averaged **58.4**, with slowest 5% around **53**: not a locked 60. Later chapters unverified. |
| **Minecraft: Story Mode** — `CUSA06409` (Europe) | **1.00** (base game) | Playable, early game | **About 60** in the Xbox main menu | Title screen, menu, game start and audio on Xbox. Episode 1 opening dialogue on PC. | Xbox checks used the standalone runtime included in 0.1.4.517. Public host and import tested on PC. Later episodes and online features unverified. |
| **God of War (2018)** — `CUSA07408` | **1.35** | In-game in earlier standalone development tests; below target performance | **16–17.7** in the later standalone test | Opening gameplay, including the Leviathan Axe swing prompt | This later performance trial was **not integrated into XStation's packaged engine**. Earlier memory/startup failures and slowdowns occurred; sustained 30 FPS and later progress unverified. |
| **Detroit: Become Human** — `CUSA08344` | **1.00** (base game) | In-game in development tests; limited first-chapter route | **27.9–28.3 average** on the tested walk; **29–30** in lighter stretches, slower in heavier sections | Chapter 1, **The Hostage** tutorial/hallway route; intro also reached | Later tuned runtime differs from the packaged snapshot. Streaming/shader hitches remain; Audio3d is implemented as a silent sink, so audio support is incomplete. Later chapters unverified. |

Use these game versions with the listed title IDs. Other updates and regions are unverified; a different executable can fail the preparation/version check. Bloodborne needs the **1.09 update applied to the game executable**; base-game metadata alone does not confirm that the update is present. These numbers describe the PS4 game version, separate from the XStation app/package version. Version 0.1.4.1 can accept another title ID after its prepared image exactly matches an existing engine; the gameplay measurements here remain specific to the listed title IDs.

### Bloodborne add-ons

Version 0.1.4.519 recognizes The Old Hunters, Messenger Yharnam Hat and Messenger Top Hat for US CUSA00900 v1.09. The Xbox runtime reported all three installed. This check covers detection only. Import your own add-on packages via **Add Game**.

## Not verified

| Game | Status |
| --- | --- |
| **Uncharted 2: Among Thieves** | No confirmed gameplay/FPS test. Inclusion in the collection's game files does not establish compatibility. |
| **Uncharted 3: Drake's Deception** | No confirmed gameplay/FPS test. Inclusion in the collection's game files does not establish compatibility. |
| **Marvel's Spider-Man (PS4)** | No title runtime supplied in this repository; no XStation gameplay/FPS result. Separate launcher projects and dashboard artwork are not proof of support here. |
| Other PS4 games | Not established by these seven integrations. |

## Reading the numbers

- **TLOU's optional “60 FPS (FSR)” setting uses frame generation.** One recorded run presented **55–59 FPS** while the game itself ran at **28–29.5 FPS**. That is not native 60 FPS simulation/input response; the table uses frame generation off.
- **Bloodborne** renders at 540p or 720p with a choice of 30 FPS or Native 60 FPS.
- **Uncharted's uncapped result is scene-specific.** Later 30-cap tests still recorded loading/streaming dips; one earlier same-route memory test sampled dips to 22–26 FPS.
- Warm caches improve repeat runs. For example, Bloodborne's cold cache-fill load briefly fell to 3–14 FPS, while the repeat cached load dipped to 42–47; gameplay in that measured scene remained 59–60.
- These are short development measurements, not a cross-title benchmark. Some captures/profiling introduced hitches. No FPS or memory figure here guarantees stability throughout a game.

## Bloodborne 1.09 performance

Version 0.1.4.504 averaged **59.45 FPS** in 58 seconds of Xbox Series X gameplay at 720p with Native 60 selected. The measurement excludes the first four seconds after loading. During a transition into a new area, the slowest two seconds averaged **51.2 FPS** and the longest frame took **76 ms**. Memory peaked at 4,937 MiB of the 5,120 MiB app budget.

Starting with 0.1.4.505, select Bloodborne and press **D-pad Up** to switch between 30 FPS and Native 60. **D-pad Down** switches between 540p and 720p. In 0.1.4.512, fresh installs start at 720p with Native 60 FPS. Updates preserve your saved settings. Native 60 uses adaptive buffering.

The package includes 883 shader records and 1,181 pipeline keys for local shader preparation. An update from an older cache can trigger a one-time rebuild.

## Bloodborne and the Potatoborne mod

- **XStation includes no game assets or mod files.** Version 0.1.4.86 generates a lighter texture pack locally from your own Bloodborne 1.09 files on first Play. It keeps the originals and writes a separate `GameData109-lite` folder, requiring about **2.2 GB** of extra storage.
- The generated pack drops the two largest mip levels of supported textures, with a minimum size of 64 pixels. This reduces texture detail and memory use; it is separate from rendering resolution. Existing compatible lite folders are reused.
- A preparation progress screen appears while the pack is made, then the game starts automatically. Bloodborne defaults to **30 FPS**; an explicit 60 FPS choice remains saved.
- Earlier Hunter’s Dream measurements from November 7–13, 2026 were recorded without mods.
- Some development tests on **November 22–24, 2026** used the separately installed [Potatoborne](https://www.nexusmods.com/bloodborne/mods/387) mod by Kyoski. It reduces textures and changes additional game content. It was subsequently removed from the test console; neither that mod nor its files are bundled with XStation.
- Version 0.1.4.80 introduced fixes for the incorrect glow/colors and loading crashes. Full-game stability remains unverified.

## Test scope

Measurements include the December 22 Bloodborne release test and earlier standalone title builds where noted. Raw logs, screenshots, game files and saves are not distributed.

Historical snapshot hashes are recorded in [engines/manifest.json](../engines/manifest.json); fresh build hashes are in [BUILD-VALIDATION.json](BUILD-VALIDATION.json). Neither file claims binary equivalence between those versions.

For future reports, record the console model, runtime/driver hashes, game version, resolution/texture settings, frame cap/generation setting, checkpoint, cold/warm cache state, test duration, average/low FPS and furthest point actually reached. Update a title's progress only after that route is verified.
