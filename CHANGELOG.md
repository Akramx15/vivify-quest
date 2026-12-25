# Changelog

All notable changes to Vivify Quest are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

"Converted" maps are PC ("Windows") bundle maps that the mod converts on the
headset. When a release changes how bundles are converted, it bumps the
conversion cache version, and cached conversions are redone automatically.

## [Unreleased]

Not tried on a headset.

### Changed

- **Replay4Vivify 0.6.1 renders AV1 with SVT-AV1.** Renders took about a
  minute for each 1% of a v3 Chroma map on a Quest 3S. SVT-AV1 4.3.0 (preset
  10, fast decode on, built for phones) replaces libaom: on a computer it
  encoded 1080p60 2.4 times as fast as libaom at its realtime speed, and it
  has Arm Neon code for the headset. VP9 still uses
  libvpx. During a software render the log now says every 10 seconds how many
  frames a second are made and how much of the time the game waited for the
  encoder, so a slow render shows whether the encoder or the game holds it
  back. Third-person renders already show avatars: the game's own, or a
  custom avatar through HighSaber's AvatarExtender. Not tried on a headset.

### Added

- **Replay4Vivify 0.6.0 records, and renders AV1 and VP9.** It records every
  play itself as a BSRP file (HighSaber's format: a BeatLeader recording with
  the colours, the ReeSabers preset and saber tricks beside it), and reads
  them back. The recorder is HighSaber's, ported from BeatLeader's (MIT). A
  play that Vivify or BeatLeader recorded too is listed once. The new Encoder
  setting replaces HEVC on/off and adds AV1 (libaom) and VP9 (libvpx), encoded
  on the processor; the game waits for the encoder, so no frames are lost.
- **VTR in every release.** Each Vivify release now carries VTR (Vivify to
  ReeSabers), built from trail-b1az3r/vivify-to-reesabers the way its own
  release builds it (new build-vtr job). VTR 0.2.7 (on its own repository)
  forces your saber and note colours on converted parts, which earlier
  versions left white (only maps with fixed colours, like Get Your Wish, came
  out right), and adds a "Convert Notes" button that converts only a map's
  notes, chains and bombs.
- **Score submission check (Pseudo-PC investigation).** At the start of each
  Vivify level the log says whether BeatLeader can upload the play and, if
  not, which mod turned submission off. BeatLeader's Quest mod uploads unless
  a mod registers a MetaCore submission disabler, and BeatLeader's server
  checks Quest replays of Vivify maps exactly as it checks PC ones (nothing in
  either names Vivify or requires a PC headset), so no change to the reported
  headset is needed or made.
- **Preparation bar for Convert All PC Bundles.** The bar on the floor, where
  SongCore shows its loading bar, now also follows the bulk conversion (maps
  done, shaders in the current map). The bar logs once when it first shows,
  and logs the error if it cannot be drawn.
- **Memory checks with map texture cameras.** Every 5 seconds of a level with
  texture cameras the log can record free memory and what the game holds;
  under 450 MB free, the textures of cameras that no longer draw are given up
  before Android ends the game.

- **Log server warning.** In the main menu, the level list and the results
  screen (never the pause menu or a level), a popup says when the Send Logs
  server is overloaded, down or starting up, each with its own message. A
  state is shown once until the server is healthy again; Vivify checks at
  most every five minutes, and only with Send Logs on. Logs that could not be
  sent stay on the Quest and go later.

### Changed

- **Geometry Patch V4 handles far more shaders.** It now takes the loops
  compiled shaders really have, packs vertex data so shaders that need normal,
  tangent and UV at every corner fit, gives all variants of a shader one mesh
  layout, and builds up to 2.5x smaller meshes for effects made of separate
  triangles. 42-flux's note dissolve and outline are the first real shaders to
  gain from it. V4 stays off by default. Converted bundles are rebuilt once
  (converter 43).
- **V4 is checked against the real thing.** A new test runs each original
  geometry shader and its V4 version on a software GPU and compares every
  primitive they draw; it runs with the other checks on every pull request.

### Fixed

- **The mod links again.** VivifyAccessibility.cpp used
  ShadowCastingMode::Off without its header, so both Vivify builds failed at
  the end.
- **build-vtr runs again.** qpm-action looked for VTR's qpm.json in the
  repository's top folder.
- **Geometry shaders that use the primitive number.** They read an undefined
  value on Quest (Through The Screen's visualizer, AreaLit's light meshes).
- **Shards across the view with V4.** When a mesh could not be prepared and
  only the geometry shader placed it on screen, its raw vertices were drawn;
  nothing is drawn now.
- **End Times on Quest 2 (still crashing).** Quest 2 now draws 3 map texture
  cameras every frame and 1 in turn (was 4 and 2), and past 32 the oldest keep
  their last picture instead of taking turns (End Times reaches 314).
- **Keep Native Runway did nothing to see.** Turning the game's runway objects
  back on did not show them on most maps: maps flatten their children or draw
  their own world over them. Vivify now also draws its own runway on the
  player's play area: a dark platform with light edges and a four-lane track
  40 m ahead, with the game's plain lit shader, on a layer every camera draws.
- **No map saber trail with ReeSabers.** The trail's component sat on the
  game's saber model object, which ReeSabers switches off to hide the game's
  saber, so it never ran (no "drawing" line in any ReeSabers log). It now sits
  on the game's saber itself.
- **"not loaded: custom-json-data" warning on every 1.40.8 log.**
  CustomJSONData registers as "CustomJSONData"; both names are accepted.

- **Aether (and other maps) crashing as the level starts.** The converter
  marked every mesh readable so lowered geometry could rebuild it, including
  meshes whose vertices Unity streams from a companion .resS file and never
  keeps on the CPU. Reading those crashed the game (Aether has 8). Such meshes
  are now left as they are and draw as the plain mesh. Converted bundles are
  rebuilt once (converter 42).
- **Send Logs uploads failing since Nov 28.** The relay's 1.6 MB
  deduplication index cost more CPU per upload than the free Worker allows,
  so uploads ended in Cloudflare "exceeded resource limits". An index that
  large is now replaced by a fresh one (the savings totals carry over), and
  the 0.16.8 relay fixes, which had not been deployed, are live. The relay's
  health answer now says `status`: ok, starting, overloaded or down.

- **Geometry effects vanishing partway through a map** (Aether's second half,
  the effects that crawl toward the player). The low-FPS geometry watchdog
  tripped on one long frame, such as a shader compiling mid-song, and then
  switched every geometry effect off for the rest of the map. It now waits
  until 10 seconds into the song, needs 1.5 seconds of slow frames over at
  least 8 frames or three stalls of half a second in a row, and says in the
  log which one tripped it. A trip no longer saves the geometry settings off,
  except when V4 falls back to V3; quitting the game after repeated trips
  still does, as before.

- **Through The Screen pitch black the whole map.** The AreaLit light pass is
  a geometry stage that draws only in the light camera, so it is no longer
  counted or switched off by the watchdog or the separate-eye stall guard.
  The stall guard now needs a second stall within 5 seconds.

- **Prepare Shaders Before Playing** now draws one small triangle with each
  pass into a tiny texture, because on Quest the driver only finishes a
  shader on its first draw. Multiview variants are still only bound. The log
  line counts drawn passes.

## [0.17.0] - beta 14

Not tried on a headset. Conversion cache version 41; converted maps are
reconverted once.

### Fixed

- ReeSabers tricks on map sabers work on both hands. A ReeSaber that carried
  another script was never kept for tricks; three or more ReeSabers could leave
  one hand unpaired; and a hand that never held still enough never learnt where
  it rests. The log now says per hand when its rest is learnt and when it first
  tricks, or why it has not after 10 seconds.

- Map saber trails draw with ReeSabers: the trail renderer stays at the scene
  root, switched on, on a layer the camera draws, and it follows tricks. The log
  says once what the trail draws.

- The progress bar while a map's PC bundle converts draws on Quest (white
  sprite and UI material, as SongCore's bar). "Convert All PC Bundles" moves
  its bar shader by shader, and the desktop converter shows a progress bar.

- The photosensitivity warning wraps its text inside the window.

- **Lifelike's mirror on 1.40.8** (the runway and water reflection turning
  with the head, with an upside-down copy below). New per-map setting
  **Measured Mirror Layout** (Map Settings, on by default). Off draws the
  game's mirror reflection exactly as the game does: no turning over, no
  half-width squeeze and no eye pose from the mirror test. Lifelike uses the
  Separate-Eye Renderer, so its mirror is drawn by the one-eye eye cameras;
  the log now says once per map which camera draws it, into which half and
  whether it is turned over ("Vivify mirror: one-eye camera ..."), or that the
  setting is off. Not checked on a headset: trying the map with it off, and
  the "Vivify mirror" log lines, tell which layout is right.

- **End Times crashing on Quest 2.** Its memory sequence spawns a camera prefab
  about every 0.7 seconds, each with two cameras drawing the whole scene into
  a 900x600 texture, and keeps them until 110 seconds in: 157 prefabs, 314
  extra scene draws a frame at the peak. The Quest 2 session log ends at
  15.5 seconds with 46 of them. Map cameras that render into textures now
  have a budget: the newest draw every frame (Quest 2: 4, others: 8) and the
  rest take turns (2 or 4 a frame), so every in-world screen still updates,
  less often. On Quest 2, or past 16 such cameras, their textures are drawn
  at half size (900x600 would be about 680 MB at the peak). The log says
  when the budget applies.
- **ReeSabers tricks worked for one hand only.** Each ReeSabers saber was
  paired with the nearest game saber when it was first seen, sometimes
  before the game knew both, so one could get the other hand's saber; its
  offset never held still, no rest was learnt and that hand never tricked.
  Pairing now waits for both sabers and goes by the least total distance,
  until each has learnt its rest.
- **No map saber trail with ReeSabers on.** With no game trail to follow, the
  map's trail copies whatever trail renderer the game has loaded, and with
  ReeSabers that is one ReeSabers switched off, so the copy was off too. The
  map's trail renderer is switched on (object, renderer, layer) and kept on
  each frame; the log says once if something switched it off.

### Added

- Converter C API: `vivify_convert_progress` (API version unchanged).

- **Geometry CPU Patch V4 lowers real maps' grass.** Two things every Unity
  stereo-instanced program has made V4 refuse every real map tried: the
  `UNITY_RUNTIME_INSTANCING_ARRAY_SIZE` preprocessor block and the
  `gl_Layer = eye;` write. The block is now kept (declared once), and the
  write dropped in multiview programs, where it does nothing. Yoi Okashi's
  Roystan/Grass goes from flat (V3) to cpu-v4 on all 8 variants, all linking
  with glslang; Lifelike's grass, whose blade count is a uniform, stays on
  the Separate-Eye route as designed. Host tests and
  docs/GEOMETRY_CPU_PATCH_V4.md ("Real-map results") cover it.
- **Preparation progress bar.** Where SongCore shows "Loading songs", Vivify
  now shows which step getting a map ready is on (downloading, converting,
  checking shaders, downloading PC shaders, preparing shaders, of 5), how far
  it has got (conversion counts shaders, preparation counts materials), and
  "Ready" when the play button comes back, or why the map cannot be played.
- **Export / Import Settings (JSON)** (Advanced, Maintenance): every Vivify
  setting, each map's own included, to and from
  Mods/Vivify/VivifySettings.json. Import takes two presses.
- **Accessibility** (Advanced, new category):
  - **Show Epilepsy Warning** (on by default). Before a map with 24 or more
    screen effects (Blit events) in a difficulty, or 6 or more starting
    within two seconds, a window warns about flashing and offers Don't Play,
    Turn Off Blits For This Map, or Proceed. The play button waits for the
    answer, which is kept per map.
  - **Vertigo: Keep Native Runway.** Keeps the game's own platform and track
    (PlayersPlace, TrackMirror, Construction) visible under the player on
    Vivify maps that hide or flatten them.
  - **Vertigo: 96-120 Hz Refresh Rate.** During Vivify maps the headset runs
    at the highest rate it offers between 96 and 120 Hz (through OVRPlugin,
    both game versions), back afterwards, with Auto Effect Resolution kept
    on so frames keep up.
  Both vertigo aids can also be set per map (Map Settings).
- **Ambient occlusion shaders.** Screen-space AO and outline shaders read
  `_CameraDepthNormalsTexture`, which the main camera never rendered, so they
  read an empty texture. The bundle scan now finds them, and for such maps
  the camera renders depth-normals with depth while the map plays. Converter
  tests cover the scan (164 pass).

### Changed

- **Menu:** each advanced category shows how many settings it holds, and
  opening one closes the others, so the list stays short in VR.

### Not done

- **"Pseudo-PC" BeatLeader headset spoofing** was not built. Making
  BeatLeader believe a Quest is a PCVR headset so it accepts scores would
  misreport the device to a third-party leaderboard to get around its rules.

## [0.16.12] - beta 13

Not tried on a headset. Conversion cache version 40; converted maps are reconverted once.

### Security
Found by fuzzing every parser that reads downloaded bytes (tools/fuzz, new)
and by reviewing the download paths. None needs a setting; none changes how
a well-formed map looks.

- **A 1.4 KB bundle could make the converter allocate 1.6 GB** and take the
  game down on every attempt to play the map, since conversion runs on its
  own. The blocks-info table now has a 64 MB ceiling of its own, and every
  size read from a bundle header is held to what its codec can produce (LZ4
  at most 256:1, stored data 1:1) and to what the file holds, before
  anything is allocated. LZMA keeps only the absolute 2 GiB limit: it has no
  practical ratio bound. An empty stored block no longer copies from a null
  pointer (undefined behaviour, found by the same fuzzer). Fixtures:
  tools/bundleconvert/fixtures.
- **Out-of-bounds read in the shader translator.** Reflection data claiming a
  constant-buffer variable wider than one register read past the four lane
  names (undefined behaviour, garbage GLSL or a crash). Such a shader now
  keeps its stand-in like any other unsupported program. Fixture:
  tools/dxbc/fixtures.
- **A shader's storage-buffer register sized a table unchecked** (94 GB asked
  for by one fuzzed program). Storage buffers now get the 64-register ceiling
  textures and constant buffers already had. Fixture: tools/dxbc/fixtures.
- **Download URLs are checked.** The bundle repository's `downloadUrl` and
  BeatSaver's `downloadURL` were followed as given, so a bad answer could
  send the request anywhere curl goes (http, file://, ...). Both must now be
  plain https with an ordinary host (src/VivifyNetPolicy.cpp, host tests in
  tools/netpolicy). A bundle larger than 1 GB or a map zip larger than 2 GB
  is refused.
- **Map zips: 2 GB total limit, checked before anything is written.** Central
  directory records pointing at the same compressed bytes each passed the
  per-entry ratio check and could fill the headset's storage.
- **Redownload All Vivify Maps keeps a map BeatSaver no longer lists.** When
  the installed version was known but gone from BeatSaver, the latest
  version (a different map) replaced it unasked; it is now kept and the list
  says why. Maps whose version is unknown still take the latest.
- The bundle repository's answer is checked to be a JSON object before its
  members are read (an array was undefined behaviour in release builds), and
  both it and BeatSaver's answer are parsed iteratively, so a deeply nested
  reply cannot run off the stack. BeatSaver's map key is only taken when it is
  plain letters and digits, since it goes into the next request's path. The
  version choice moved to `NetPolicy::PickBeatSaverDownload`, host-tested.
- A clamped float-to-int conversion for integer rendering settings (1e40 was
  undefined behaviour).
- Host tests: the DXBC corruption test now counts UBSan reports (they exit
  0, which is how the out-of-bounds read went unnoticed). New CI jobs:
  netpolicy-tests, fuzz-smoke (every fuzz target for 30 s).

Still open: the bundle CRC from Info.dat is not checked against the
download. Unity can check it (`LoadFromFileAsync(path, crc)`),
but a second bundle with the same internal files cannot load while the first
is loaded, which is the PC-shader graft's case; that needs a headset test
before it can gate a download.

### Changed

- **CPU Geometry Shader Patch V4 (experimental, off by default).** A new
  lowerer handles points, lines and triangles, point/line/triangle strip
  output, several emissions and primitive boundaries, branches and bounded
  loops. The runtime builds per-primitive meshes with strip-to-list
  conversion and memory budgets. Turn it on with "Geometry Patch V4 (exp.)";
  V3 stays the default and the crash watchdog falls back to it. Line and
  triangle programs can read the normal, tangent, colour and UV0-UV3 of
  every corner.
- **Geometry route diagnostics.** Each converted shader is tagged with the
  route it takes (native, CPU V3/V4, kept, single-view, flat, refused) and
  why, and the log lists them per level.
- **V3/V4 comparison tool** in `tools/geometry-compare`.
- Conversion cache version 40.

- **Bounded geometry-loop lowering.** The CPU triangle lowerer now expands canonical integer `for` loops with compile-time bounds of one to three iterations, then validates the expanded program still emits exactly three vertices. Dynamic loops, nested loops, early loop exits, other topologies, and different emission counts remain on the preserved GPU geometry route or deterministic flat fallback.
- **CPU Geometry Shader Patch V4 (experimental, partial).** When the CPU
  triangle lowerer cannot handle a geometry program but the DXBC translator
  can, the converter now retains the translated geometry stage instead of
  immediately dropping it. The runtime can use its native geometry path or
  the existing automatic Separate-Eye donor path, preserving GPU-side
  control flow and emission behavior. This is limited to the DXBC translator's
  supported subset; it is not arbitrary-GS emulation. The existing V3 CPU
  lowering path remains in place for supported triangle wireframe programs.

### Fixed

- **Deterministic flat geometry fallback (V4 groundwork).** When a geometry
  stage is dropped, fragment inputs that were written only by that stage are
  explicitly initialized to zero by the vertex stage instead of being left
  as undefined GLES varyings. Native geometry pipelines are unchanged. See
  [Geometry CPU Patch V4](docs/GEOMETRY_CPU_PATCH_V4.md) for the V4 routing
  design and validation requirements.


### Changed

- **CPU Geometry Shader Patch (experimental)** is the settings name for the
  existing forced geometry-stage fallback. The CPU mesh patch and vertex-stage
  lowering support triangle-in, exactly-three-vertex wireframe-style geometry
  programs; unsupported geometry programs still use the plain-mesh fallback.
  The setting now defaults on and uses a new config key so existing installs
  receive that default. The low-FPS watchdog can still disable it.
- **Prepare Shaders Before Playing** also prepares native Android bundles,
  not only converted ones. A map that spawns its scenes mid-song made the
  driver compile each new prefab's programs on its first frame. On a Quest 3S
  (0.16.11, 1.40.8), 43a1f "you" had 7 mid-song stalls of 8 or more dropped
  frames in a row without it and 4 with it; the ones at the first scene
  changes (26-48 s) are gone. The stalls at 87 and 99 s remain: the materials
  spawned there (BlackHole, GlassNote) have GrabPass passes, which SetPass
  does not bind. Preparing the map's 50 materials takes 0.3 s in the menu.
  The crash guard still arms only for converted bundles.

### Added

- **Automatic per-eye geometry fallback for Android bundles.** The shader scan
  now detects geometry stages from Unity's per-pass stage metadata, including
  Android GLSL programs, and prepares Separate-Eye donors from the map's PC
  shader bundle without requiring a manually converted map. Maps with no PC
  donor still use their existing Android bundle fallback.

- **Vivify tab in the level setup** (beside the modifiers, Solo, full build):
  the selected map's own Effect Resolution %, Foveated Rendering, Auto Effect
  Resolution and Offscreen Culling, the rows from "Map Settings..." that trade
  looks for frame time. Same per-map storage as that window, so a heavy map
  can be eased off for itself where it is picked. It follows the song
  selection while open; on a map without Vivify its controls are greyed out.
- **Geometry shader low-FPS guard.** While playing a map with geometry
  programs, a sustained rate below about 15 FPS for one second turns off the
  geometry settings and disables matching renderers, including source geometry
  renderers whose live materials were replaced by Separate-Eye donor shaders.
  It retries once; if any
  remain active, it requests the game's normal pause-menu exit and records the
  failure in Vivify's logs. If the pause-menu exit cannot complete, it saves
  the disabled settings and requests an orderly game shutdown as a last resort.
- **Auto Off CustomModels and Auto Off ReeSabers** (Gameplay) replace "Map
  Sabers Turn Off Saber Mods": on a map with its own saber, each saber mod is
  switched off, or kept, on its own. Both start from the old setting's value.
- **Bundle Corruption Checks** (Maintenance, on by default): every asset
  bundle Vivify loads (a map's own, a download, a conversion) has its SHA-256,
  size and time kept beside it in `<bundle>.sha256`, and is checked against
  it before it loads, once per launch (ARMv8 SHA instructions where the
  headset has them, checked against the plain code first). A bundle that
  hashes differently while its size and time say nothing rewrote it is
  damaged: a damaged conversion is removed and made again, a damaged Quest
  bundle downloaded again (or the PC build converted), and otherwise the play
  button says the map's bundle is damaged. A download is read back and must
  hash as what was received. A rewritten file is recorded again. Host tests:
  tools/bundleintegrity.
- **Replace Replay With Replay4Vivify** (Maintenance, full 1.40.8 build):
  switches Metalit's Replay off (its library kept in
  Mods/Vivify/DisabledMods) and Replay4Vivify on, downloading it from this
  version's release if it is not installed. Off brings Replay back and
  switches Replay4Vivify off. Takes effect at the next start; a Replay
  installed again by a mod manager is switched off again at launch. Host
  tests: tools/replayswap.

### Fixed

- Fixed a Quest Android compile error in the geometry watchdog's renderer
  activity check by using Unity's `GameObject` wrapper correctly.
- **Replays render as Vivify replays with either Replay mod installed.** With
  Replay and Replay4Vivify both loaded, Vivify asked only Replay4Vivify
  whether a replay was playing or rendering, so a replay started from
  Replay's button was drawn as live play (headset camera, no single-view
  programs) and rendered blank or wrong. Both are asked now. The updater no
  longer installs Replay4Vivify beside Replay (they load together and render
  wrong) unless Replace Replay With Replay4Vivify is on; the log says when
  both are installed.
- **ReeSabers is switched off fully on a map with its own saber.** Its blades
  and trails could come back: only a renderer's first material was checked
  for ReeSabers' shaders, the ones it turned back on stayed on until the next
  sweep (ten seconds), and its kept tricks saber was hidden again only every
  30th frame. Every material is checked, whatever was switched off is kept off
  every quarter second (every frame for the tricks saber), and the sweep runs
  every three seconds. In a replay the tricks saber is not kept (a replay has
  no trick input), so ReeSabers is off there too.

## [0.16.11] - beta 12

Not tried on a headset. No conversion change.

### Added

- **ReeSabers tricks on maps with their own saber** ("ReeSabers Tricks On Map
  Sabers", on by default). ReeSabers does its tricks (spin, throw) on its own
  per-hand saber, ReeSabers::ReeSaberController, which Vivify switched off on
  such maps with the other saber mods, so a trick moved nothing visible. That
  saber now keeps running with its renderers off, and just before the main
  camera draws, the map's saber is moved by how far ReeSaber has gone from
  where it rests relative to the game's saber (learnt from 15 still frames,
  so ReeSabers' own offsets carry over). The map's trail stays with the hand.
  The log names the kept ReeSaber per hand and the first trick that moved
  the map's saber.
- **Lifelike's grass draws without changing settings** ("Auto Tessellation
  Maps", on by default). Its Bytesized/Grass is a tessellation and geometry
  shader, which only the Separate-Eye Renderer with Triangle Tessellation can
  draw, and both default off. The background bundle scan now notes a map
  whose shaders tessellate, and turns both on for that map alone (its own map
  settings still win), selecting it again so its eye bundles are prepared.
  Checked on the host with Lifelike's real PC bundle: Bytesized/Grass
  translates for the tessellated scene eyes (0 refused, 0 left untranslated),
  all 30 of its tessellation programs compile and link with glslang, and the
  scan of a normally converted bundle names Bytesized/Grass. Not drawn on a
  headset yet; the Lite build still has no tessellation.

## [0.16.10] - beta 11

Not tried on a headset. No conversion change.

### Fixed

- **Field Of View % changes the view now.** 0.15.12-0.16.9 widened the main
  camera's projection, and the headset put its own back before every draw
  (every log: "the headset replaced the widened projection"; set m00 0.7976,
  drawn with 0.9173). Vivify now widens the view angles the OpenXR runtime
  hands the game (xrLocateViews) and gives the compositor the real ones when
  the frame is submitted (xrEndFrame), so the wider picture is fitted into
  the headset's view, like a flat game's FOV slider. The log says whether the
  runtime could be hooked, and 30 frames in whether the camera draws widened.
  Both builds: on Beat Saber 1.40.8 the Oculus XR plugin's OVRPlugin runs on
  OpenXR as well. OVRPlugin and the OpenXR loader are found by their loaded
  path when the bare name does not reach them, hooking is tried again at the
  next two map starts if it fails, and angles the game submits that do not
  match the widened ones (the Oculus XR plugin's symmetric projection) are
  narrowed back by the same factor.
- **Beat Saber 1.45.3: Vivify maps did not play (issue #166).** No mod manager
  has Noodle Extensions, CustomJSONData or Tracks for 1.45.3, and the 1.45.3
  QMOD listed CustomJSONData and Tracks without a download and did not list
  Noodle Extensions, which every Vivify map needs. The 1.45.3 QMOD now names
  all three with links to the ports on the latest release, so a mod manager
  installs them with Vivify. The first level selected logs which of them is
  not loaded, and the log headers say which game the build is for.
- **Replay4Vivify 0.5.4 reads replays again.** The fork it came from read
  BeatLeader-format replays wrongly (five header strings skipped, the header
  read twice), so neither Vivify's nor BeatLeader's replays played. Its code is
  now Metalit's Replay unchanged, plus Vivify counting as a recorder and the
  greyed-out button for levels without replays (replay4vivify/UPSTREAM.txt).

### Changed

- **Replays with BeatLeader installed.** Vivify used to record nothing when
  BeatLeader was installed. It now records every play, and when the level ends
  waits up to 20 seconds for BeatLeader's replay of the same play: if
  BeatLeader saved one (and uploads it, where the map is supported), Vivify's
  copy is dropped and the Replay mod uses BeatLeader's; if not, Vivify's is
  kept. Record With BeatLeader keeps Vivify's copy either way.

## [0.16.9] - beta 10

Not tried on a headset. No conversion change.

### Added

- **Replay4Vivify, a separate QMOD in each release.** Built from the new
  replay4vivify/ folder (from donoigabriel6-a11y/Replay4Vivify, itself a fork
  of Metalit's Replay; see replay4vivify/UPSTREAM.txt). It watches and renders
  the replays Vivify records on the headset, with no BeatLeader or ScoreSaber
  installed: it now counts Vivify as a recording mod, where it used to show
  "Install BeatLeader or ScoreSaber to record replays". Install it instead of
  Replay, and turn on Record Replays in Vivify's settings. Built for Beat
  Saber 1.40.8 by a new build-replay4vivify job; a failure there does not hold
  Vivify's release.
- **Replay4Vivify's replay button always shows** (0.5.3). It used to appear
  only for levels that already had a replay, and because Vivify did not
  recognise Replay4Vivify (below) nothing was ever recorded, so the button
  never showed up. For a level without replays it is now shown greyed out,
  with a hint saying how to record one.

### Fixed

- **Vivify did not see Replay4Vivify.** Vivify looked for the Replay mod only
  by the id "replay", so with Replay4Vivify ("replay4vivify") its recorder
  said the Replay mod was missing, and renders were not recognised (no
  single-view shaders for the render camera). Both ids are now recognised,
  Replay4Vivify first.

## [0.16.8] - beta 9

Not tried on a headset. No conversion change. The log relay changes take
effect once the relay is deployed (`npx wrangler deploy` in tools/log-relay).

### Fixed

- **Send Logs failing with "Worker exceeded resource limits".** The LOGS
  branch had grown to about 49,000 files (2.2 GB). Every upload read the whole
  branch listing in one request, and then again for a size cleanup, which
  went past the relay's limits -- and past what GitHub returns untruncated --
  so uploads failed and the cleanup that should have shrunk the branch never
  ran. The relay now reads the branch one folder level at a time: an upload
  reads only the top folder, the size and 30-day cleanups run from the hourly
  scheduled task one day folder at a time and remove whole old days at once,
  the dashboard reads one day at a time, and the health check reads only the
  day list. The dedupe index (1.6 MB, rewritten by every upload) keeps only
  content seen in the last two days. New relay tests.
- **Through The Screen's lighting turned off again by the stall guard.** When
  a frame stalled with geometry-shader effects drawn per eye, every such
  effect in view was turned off for the rest of the map, AreaLit's light pass
  included -- which draws nothing in the eye views and so cannot have caused
  the stall, but turning it off emptied the light texture and the room went
  black. Geometry stages that draw nothing in a perspective camera are no
  longer suspended.
- **Log floods.** The main camera's culling mask is logged only during levels,
  at most 20 changes a level (another mod flipping the menu camera's headset
  layers wrote 721 lines in one session); "scene depth texture enabled" once a
  level instead of every frame; a crash-recovery skipped effect once a level
  instead of every time the map starts it; the VRCenterAdjust isolation note
  once per method instead of every frame.

## [0.16.7] - beta 8

Not tried on a headset. No conversion change.

### Fixed

- **Aether's glass showing a frozen camera picture after the rift.** Aether's
  glass rocks and shockwaves refract a named screen grab (_GrabTexture1).
  While the rift's exploding triangles are on screen the Separate-Eye
  Renderer draws each eye on its own and gives each eye its own copy of the
  grab, also under that plain name. That copy was left bound afterwards, so
  when the map went back to drawing both eyes together the glass read a
  one-eye picture from an earlier frame, under a name the two-eye shaders
  read as a two-layer texture. Whatever was bound under the name before the
  eye renders is now put back after them.

## [0.16.6] - beta 7

Not tried on a headset. Converted maps are converted again once (conversion
version 38 -> 39).

### Fixed

- **Lifelike's grass.** Its shader (Bytesized/Grass) tessellates each ground
  triangle by how long its edges are against how far they are from the
  camera, then grows blades in a geometry stage. The tessellation translator
  only knew a fixed, material-set amount of tessellation and refused it
  ("unsupported hull phase structure"), so the grass never drew. That shape
  is now translated too: each edge's factor is its world-space length over
  the camera's distance to its middle, capped by the material's maximum,
  plus its base, with fractional-odd spacing as on PC. Needs the
  Separate-Eye Renderer and Triangle Tessellation on, as Yoi Okashi's grass
  does. Checked offline: the grass converts for both eyes and the single-view
  copy, and every five-stage program links.
- **A green patch over the pause menu in maps with tessellated or
  geometry-shader scenery (Yoi Okashi's grass).** While paused no eye images
  are drawn, and the main camera drew those materials without their extra
  stages: the bare ground mesh in the grass colour. Those renderers are now
  hidden while paused and come back on resume.

## [0.16.5] - beta 6

Not tried on a headset. Converted maps are converted again once (conversion
version 37 -> 38).

### Fixed

- **Black floors and objects in AreaLit maps (Through The Screen's floor, TV
  body and TV-in-TV frames).** AreaLit lights a room from a small data
  texture that the map's orthographic light camera fills with a geometry
  shader. The converter linked that pass for the headset's two-eye view, and
  a two-eye program cannot draw into the light camera's plain texture, so
  the texture stayed empty and every AreaLit surface was unlit. A variant
  whose geometry stage returns at once unless the camera is orthographic
  (the same proof the separate-eye renderer uses) is now linked single-view,
  geometry stage and all: the light camera runs it directly, whatever the
  settings and from the first play. In the headset view it is not drawn,
  which is what its geometry stage would have done there. The conversion log
  counts these variants.
- **Fully dissolved notes drawn whole (Through The Screen's real notes, which
  are hidden while copies play on the TV).** Quest Noodle Extensions gives a
  note its dissolving material only while its dissolve is above 0, so at
  exactly 0 (fully gone) the note kept its plain material, where the cutout
  does nothing. While a Vivify map plays, a note whose cutout is set above 0
  now gets the dissolving material. This works around Noodle Extensions; the
  first time it applies in a level, the log says so.

## [0.16.4] - beta 5

Not tried on a headset. Converted maps are converted again once (conversion
version 36 -> 37).

### Fixed

- **A light effect drawn inside the player (Through The Screen, AreaLit
  maps), with Flat Geometry Effects on.** AreaLit's light-mesh pass is only
  meant to draw in the map's small orthographic light camera, where it fills
  the light data texture: its geometry stage throws every triangle away in
  any other camera. With the geometry stage dropped, the converter drew the
  plain light meshes in every camera instead, so the headset view got the
  sky-light sphere around the player, the light box inside the TV and the
  TV's light quad. A dropped geometry stage that opens with a check reading
  only uniforms (here "not an orthographic camera: draw nothing") now keeps
  that check in the vertex stage. The conversion log counts these as
  "keep the stage's camera check". New geometry-lowering tests.

## [0.16.3] - beta 4

Not tried on a headset. No conversion change.

### Added

- **Use Windows Bundle For All Maps** (PC Maps). Plays every map from its
  Windows (PC) bundle, converted on the headset, even when it ships a Quest
  bundle. Each map's own Use Windows Bundle choice is stored separately and
  left as it is: turning this off brings every map back to its own choice.
  The This Map button still sets the map's own choice and says when the
  all-maps switch is on.
- **The whole Performance category in Map Settings.** Besides Screen
  Effects, Game Bloom and the Flat-Screen Effect Guard, a map can now have its
  own Effect Resolution %, Field Of View %, Foveated Rendering, Far Culling,
  Note Draw Distance, Auto Effect Resolution, Separate Eyes Follow Effect
  Resolution, Separate Eyes Keep Scene Depth and Offscreen Culling. The
  number settings are steppers whose lowest step is "default" (follow the
  main setting); the switches go default, ON, OFF as before.

## [0.16.2] - beta 3

Not tried on a headset. Converted maps are converted again once (conversion
version 35 -> 36).

### Fixed

- **Shaders seen from the left eye in both eyes (Through The Screen's
  raymarched room, Frautcres/WaveBackground).** A vertex program written
  without per-eye setup has the eye index folded to 0 when compiled: it reads
  the left eye's view-projection rows of the stereo camera block by fixed
  index. Converted for the headset's two-eye pass, the right eye then drew
  those objects from the left eye's position: the white-then-grey section's
  raymarch came out misplaced and broken. 0.15.42 fixed this for pixel
  programs; vertex programs now read each eye's rows too. The same applies
  when the block's variables keep their own names (`unity_StereoMatrixVP`
  and the rest, and `unity_StereoWorldSpaceCameraPos`). A translator test
  checks it.

## [0.16.1] - beta 2

Not tried on a headset.

### Fixed

- **Through The Screen: sabers invisible the whole map.** The map does not
  replace the saber. It assigns a glow `Additive`ly, on top of the player's
  own saber, coloured with the player's saber colours (`_TTS_ColorL/R` set to
  `baseSaberAColor`/`baseSaberBColor`). "Map Sabers Turn Off Saber Mods"
  treated any map saber as a replacement and switched off the player's saber
  mod (ReeSabers, CustomModels). That mod had already hidden the game's own
  saber, so only the half-transparent glow was left. Saber mods are now only
  switched off for a map saber that replaces the saber (not `Additive`). The
  reference recording (you sent it) shows ordinary red and blue sabers with a
  glow throughout.

## [0.16.0] - beta 1

Not tried on a headset.

### Fixed

- **Field Of View % did nothing.** Every log since 0.15.16 says why: "the
  headset replaced the widened projection". Vivify widened the eye views
  during the frame's update, and the headset's runtime put its own back
  before the camera drew. They are now widened just before the main camera
  culls, every frame, and checked just before it draws. Half a second into a
  map, the log says whether the headset kept them ("as the camera draws, the
  headset kept ..."). The main camera's Vivify component now stays on while
  Field Of View is above 100%, which this needs.
- **Mirrors drawn by one-eye cameras (Luminescent's lake, Lifelike).**
  0.15.54's mirror test read the game's mirror shader on a headset (0.15.55
  log). In its one-eye form it reads only the left half of the reflection
  texture, across the whole view: it always expects the two-eye side-by-side
  layout. A one-eye camera's reflection was drawn across the whole texture,
  so it showed stretched to twice its width and out of place. That happens
  whenever the Separate-Eye Renderer draws the scene once per eye, which maps
  reading a screen grab (Luminescent's water) cause. A one-eye camera's
  reflection is now drawn into the half the shader reads.
- **The mirror test's two-eye reading was not valid.** It drew the mirror
  with a screen copy, but the two-eye program positions its quad with the
  eyes' own view, so the test picture landed anywhere. The 0.15.55 log shows
  mixed colours. It now draws a large quad two metres in front of the
  headset, as a mirror would be seen. Nothing was changed by the invalid
  reading.
- **GraphicsTweaks dependency id.** The mod's id is `graphicstweaks`; mod.json
  had `GraphicsTweaks`, which no mod manager could match.

### Added

- **Desktop HUDs in the headset (End Times).** Since 0.15.53, an effect like
  End Times' `Aeroluna/OverlayUITex` runs its headset path, as on PC VR,
  which leaves its desktop HUD out. While such an effect is on, its HUD
  texture is now shown on a panel two metres ahead of the head, 1.4 m tall,
  drawn as an object in the scene. Both eyes see it in the same place, and it
  cannot cover or grey out an eye the way painting it into each eye's picture
  did. It is drawn with the game's UI shader, so it shows wherever the HUD
  texture is not transparent.

### Notes

- **Lifelike's grass** is `Bytesized/Grass`. The ground mesh is tessellated
  by distance: each edge's density is its length over its distance from the
  camera, capped. A geometry stage then turns each resulting point into a
  blade: a 7-vertex strip, three bending segments and a tip. Neither stage
  can run in the headset's two-eye pass, so only the Separate-Eye Renderer
  draws it. The 0.15.55 lowering handles only one triangle in and three
  corners out, not this.
- The reference videos could not be downloaded here: YouTube asks for a
  signed-in browser. Only their preview frames were looked at.

## [0.15.55]

Not tried on a headset. Converted maps are converted again once (conversion
version 34 -> 35).

### Added

- **The converter recognises wireframe-style geometry effects and draws them
  properly.** The headset draws a map in one two-eye pass, where a geometry
  stage cannot run. Until now such a stage was dropped (with "Geometry
  Effects Both Eyes" on, or where it does not translate). Wireframes then
  came out as solid shapes and exploding triangles as the plain mesh.
  - The converter now recognises the commonest kind: a stage that takes one
    triangle and emits exactly its three corners. That covers solid
    wireframes such as Aether's `Mawntee/Beat Saber Wireframe 3D-Noise`, and
    triangle explosions such as `Swifter/TriangleExplosion`.
  - Such a stage now does its work in the vertex stage. The vertex code runs
    once for each corner of the triangle, then the original geometry code runs
    over the three results, and each vertex keeps what was emitted for its own
    corner.
  - For that, every renderer drawn with such a shader gets a copy of its mesh
    in which each triangle has its own three vertices, carrying all three
    corners in UV channels 4 to 7. The conversion keeps the meshes of a bundle
    with geometry stages readable, so this copy can be built.
  - Skinned meshes, non-triangle meshes and meshes that cannot be read still
    draw as before, as the plain mesh. The log says which.
  - In Aether, all 14 such programs lower and pass the GLSL compiler and
    linker.
  - New log lines: "Vivify lowered geometry: ..." and, after a conversion,
    how many dropped geometry stages were lowered.
  - Shapes this cannot do are left as before and the log gives the reason:
    more than three vertices out, loops, points or lines in.
  - `tools/geometry-lowering/lower_test.py` checks the lowering in CI.

### Changed

- **GraphicsTweaks dependency per game version.** GraphicsTweaks 0.2.0 is
  built for Beat Saber 1.45.3, so the 1.40.8 Vivify now asks for 0.1.13, the
  last release for 1.40.8. The 1.45.3 build switches it to 0.2.0
  (`targets/1.45.3.json` "modDependencies").

## [0.15.54]

Not tried on a headset.

### Fixed

- **The game's mirrors in Vivify maps (Luminescent's lake, Lifelike's
  runway and water).** These reflections are the game's own floor mirror.
  Luminescent stretches it to 10000 x 10000 under its water at beat 265.
  The Quest game never uses its mirrors itself; they only draw because
  GraphicsTweaks turns them on. The headset build of the mirror shader may
  read the reflection texture differently from how the game draws it: upside
  down, without picking each eye's half, with the eyes swapped, or one eye
  above the other. On your screenshots, the reflection only roughly lines up
  when looking straight ahead and drifts and tilts as the head moves, which
  is what an upside-down read looks like.
  - The first time a game mirror draws, Vivify now tests it once per launch
    of the game. It draws the mirror's own material over a four-colour test
    image, in both its two-eye and one-eye forms, and reads back which corner
    each quarter of each eye shows.
  - The game's mirror then draws its reflection the way the test measured:
    - turned over if the shader reads it upside down;
    - into the other eye's half if the eyes are swapped;
    - as one reflection from between the eyes across the whole texture if
      every eye reads the full width;
    - stacked if the eyes are read one above the other.
  - Where the test finds the game's layout right, nothing changes.
  - The log line "Vivify mirror test" gives the reading and what was chosen.
    If the reading matches none of these layouts, mirrors are drawn as before
    and that line shows the raw colours.
  - Beat Saber 1.45.3 draws mirrors with URP; there this does not run.

## [0.15.53]

Not tried on a headset.

### Fixed

- **End Times: picture in the right eye only and out of place, left eye grey
  and spreading.** The map lays a desktop HUD over the screen with
  `Aeroluna/OverlayUITex`. In a headset that effect's two-eye program passes
  the picture through unchanged, on PC VR as well; the HUD overlay is only
  for the flat desktop view. Since 0.15.10 Vivify ran the effect's one-eye
  (desktop) program in each eye instead. That put the desktop HUD across the
  headset view and broke the left eye. An effect whose two-eye program leaves
  a texture out now runs as a two-eye effect, as on PC VR. This also applies
  to 42-flux's `PostProcessing/OverlayTexture`. Fall Away's HUD text is still
  shown directly, as since 0.15.16. Only effects with no two-eye program at
  all still run once per eye.

## [0.15.52]

### Fixed

- Notes vanishing and coming back, invisible sabers, and missing map trails
  with CustomModels or ReeSabers installed (0.15.51). "Map Sabers Turn Off
  Saber Mods" switched off every object carrying any of those mods'
  components, and they put helpers on the game's own objects: CustomModels'
  note visuals on every note and arrow, ReeSabers' interop component on the
  game's saber model (which carries the map's saber), CustomModels' colour
  helper on trail renderers (the map trail's included), and even ReeSabers'
  input, framerate and menu objects. Now only an object whose every script is
  the mod's own and whose class is a saber or trail is switched off
  (CustomModels' saber and trail, ReeSabers' saber, blur saber and trail).
- ReeSabers' trails stayed on with "Map Sabers Turn Off Saber Mods": its
  blades and trails draw with its own "Ree/" shaders, and those renderers are
  now switched off for the level.
- Beat Saber 1.45.3: the QMOD did not list MetaCoreBS or flamingo, which
  Vivify loads; mod managers did not install them and Vivify did not load.
- Dependency versions are now those Vivify is built against (MetaCore 1.6.3,
  Tracks 2.5.4, paperlog 4.7.0), so a mod manager updates an older copy
  instead of keeping one Vivify cannot load with.

### Added

- Heat warning: while a Vivify map plays, the GPU temperature (where Android
  lets the game read it) and Android's thermal status are checked. After two
  minutes hot in total (GPU 72 C or more, or the system throttling), the next
  cleared level's results screen asks to let the Quest cool when convenient,
  once until the game is restarted.

## [0.15.51]

### Changed

- On a Vivify map with its own saber model or trail, other saber mods'
  sabers (CustomModels, ReeSabers) are switched off for the level, so the
  map's saber and trail are what is drawn. CustomModels' controller carried
  the map's model and its trail stood in for the game's, so the map's trail
  did not show, and in a replay render Aether's sabers did not move as
  recorded. The map's model now hangs on the game's saber and its trail
  follows the saber. New setting **Map Sabers Turn Off Saber Mods** (on);
  the log names each mod object switched off. ReeSabers' source is not
  public, so its objects are recognised by component names containing
  "ReeSaber".

## [0.15.50]

### Changed

- The nightly is built by build.yml, so it carries what a release does:
  Vivify for Beat Saber 1.40.8 and 1.45.3, full and Lite, and the 1.45.3
  ports. Before, it had only the 1.40.8 full build.

### Fixed

- The in-game updater (Stable, Nightly, Dev Build, Chosen Version) installs
  the QMOD for the game version and build it is running. Releases now hold
  several Vivify QMODs and the 1.45.3 ports, and it took the first non-Lite
  QMOD, which could be another game version's Vivify or a port. It also
  refuses a QMOD whose mod.json is for another Beat Saber version.

## [0.15.49]

### Fixed

- Aether: glass refraction and geometry-shader effects (the rift, wireframes)
  together, with the Separate-Eye Renderer on (1.40.8). Unity takes a named
  screen grab once a frame, so with the eyes drawn one after the other the
  second eye's glass refracted the first eye's image. Each eye now copies its
  own image and binds it under the map's grab names: before the opaque pass,
  where Aether's glass grabs, and before the transparent pass, for its
  shockwaves.

### Changed

- 0.15.48's automatic "Separate-Eye Renderer off" for maps that read a screen
  grab is gone: it fixed the glass by breaking the geometry effects. The
  per-map setting still turns the renderer off for a map.

## [0.15.48]

### Fixed

- Aether's glass rocks no longer ghost while the rift is on screen. The
  ghosting came from the Separate-Eye Renderer (added after 0.15.13, which
  did not ghost): the rift's geometry shader put the scene on the per-eye
  route, and Unity takes a named screen grab ("_GrabTexture1") once a frame,
  so the second eye's glass refracted the first eye's image. The renderer is
  now off automatically for any map whose shaders read a named screen grab,
  unless that map's own "Separate-Eye Renderer" setting is set; its per-map
  row shows "default (off)" for such maps. Lifelike reads no grab and keeps it.

## [0.15.47]

### Fixed

- Aether no longer gets the game killed at its ending with Geometry-Shader
  Effects on. Its final terrain explosion is a geometry shader; drawn once per
  eye by the Separate-Eye Renderer, frames took seconds and Android closed the
  game. When the game stalls (0.5 s or more, after the first 10 s) while a
  geometry-shader effect is being drawn per eye, the renderers using that
  shader are turned off for the rest of the map, and the log names it.

## [0.15.46]

### Fixed

- Beat Saber 1.45.3: Noodle maps (Vivify maps included) no longer crash at
  level start. The bundled Noodle Extensions port checked a missing
  CustomJSONData beatmap the wrong way round; the build now patches it.

### Changed

- When a level's beatmap data did not come from CustomJSONData, Vivify now
  logs which class it is once, instead of only with debug logging.

## [0.15.45] - 2026-11-20

### Added
- **Game Bloom** (Effects, and per map under This Map): turns the game's bloom
  on while a Vivify map plays, even with it off in the game's graphics
  settings, and puts the game's choice back after. Lifelike's runway text
  only shows with bloom.
- **Note Draw Distance (m, 0 = off)** (Performance): a map's own note models
  are not drawn while farther than this from you, separately from Far
  Culling. For maps whose notes are expensive to draw (Aether's wireframe
  notes).
- **Full-Res Reflections** is now a main setting (it was Advanced' "Full
  Reflection Probes") and a per-map one: a map's live reflections at the
  resolution and rate it asked for. Get Your Wish's water already ran that way
  in the last test (its probe is 512 px, every frame).
- **Separate-Eye Renderer** is a per-map setting too (This Map). Aether
  switches to it whenever its geometry-shader effects (the rift, wireframe,
  triangle explosions) are on screen, at 34-41 ms frames against 8 ms
  without, with up to 141 ms hitches each time it starts.

### Fixed
- Separate-Eye Renderer: a map material copied at runtime (a renderer's own
  instance) never got the per-eye shaders. It drew both eyes with its
  original shader and shared that shader's one named screen grab, which Unity
  takes once a frame, so the right eye refracted the left eye's picture.
  This is the likely cause of Aether's glass-rock ghosting, which only
  appears while the rift is on screen and stays fixed to the view. The
  per-eye grabs of the glass were never filled in the last test.

### Changed
- Beat Saber 1.45.3 build: CustomJSONData and Tracks still have no qpm
  release for 1.45.3, so the `Build Quest Mod (Beat Saber 1.45.3)` workflow
  now builds them (and, for players, Noodle Extensions and Chroma) from the
  ports in trail-b1az3r/ports- and installs them into the runner's local qpm
  repository before building Vivify. `scripts/use-game-target.py --local
  PACKAGE=VERSION` takes such locally built packages without looking them up
  on qpackages.com; targets/1.45.3.json now names NDK r29, as the ports use.
  The ports' qmods are uploaded with Vivify's, since nothing can download
  them on the headset. Temporary, until upstream releases.
- Beat Saber 1.45.3 build: Vivify now compiles against beatsaber-hook 9
  (`include/VivifyCompat.hpp` maps the older SafePtr, il2cpp_utils,
  il2cpp_functions and Configuration names onto it, in C++23), bs-cordl 4503
  and metacore-bs, which now holds MetaCore's Beat Saber API. 1.45.3 renders
  with URP, so the parts of Vivify built on the old pipeline do not run there
  yet: the game's ImageEffectController and MirrorRendererSO hooks are left
  out, the main post effect is a plain copy where Vivify used to run it, the
  Oculus foveation setting does nothing (the game is on OpenXR), and the
  replay recorder is not built. The 1.40.8 build is unchanged.
  `scripts/host-syntax-check.sh` checks 1.45.3 with VIVIFY_HOST_TARGET=1.45.3.
- Beat Saber 1.45.3: screen effects (Blit events) are drawn again. URP has
  no OnRenderImage, so Vivify records them into the game's own
  post-processing pass (MainEffectPostRenderPass), on the main camera's
  colour texture, into that pass's command buffer, just before the game's
  bloom. Every effect goes before bloom there, including ones a map puts
  after it. With the game's bloom/post-processing turned off that pass does
  not run and effects are not shown (the log says so). Foveated rendering
  now goes through Meta's OpenXR foveation feature (no eye-tracked mode).
  Mirrors are the game's own URP planar mirrors; the separate-eye renderer
  is not ported. Untested on a headset.
- Beat Saber 1.45.3: map cameras (CreateCamera) render into their own
  texture, colour and depth, which the map gets as before. URP renders a
  camera with a target texture as one view from the head's centre, so both
  eyes see the same image (what Single-View Map Cameras does on 1.40.8); the
  game's bloom is not applied to it. Before this, such a camera drew over
  the headset view and captured nothing.
- Beat Saber 1.45.3: the replay recorder is built again (1.45.3's
  cumulative score, its enum beatmap characteristic and environment lookup).
- Beat Saber 1.45.3: the Separate-Eye Renderer (and Triangle Tessellation,
  which runs inside it) works there again. URP allows no camera renders
  inside its render loop and calls no OnPreCull/OnRenderImage, so the two
  eye images are drawn from LateUpdate, before the frame, and copied into
  the main image's two layers in the game's post-processing pass; the map's
  screen effects then run on both eyes together. By default the main
  camera's own scene draw is dropped (two scene draws a frame), and map
  effects that read scene depth get none. New setting **Separate Eyes Keep
  Scene Depth (slow)** keeps it, for that depth, at three scene draws. With
  the game's bloom/post-processing off the renderer stays off (nothing could
  show the eye images; the log says why).
- build.yml builds Beat Saber 1.45.3 as well (job `build-1-45-3`) and puts
  its QMODs, named `-bs1.45.3`, and the CustomJSONData/Tracks/Noodle/Chroma
  ports on the release. build-1.45.3.yml is now manual-only, for the next
  game version.
- The Chroma port is built and uploaded too. The ports repository's copy is
  bsq-ports/Chroma's v1.45.3 branch without its CMakeLists.txt, so it never
  built (the step's failure was hidden by continue-on-error); the workflows
  take that file from the same upstream commit, and give Chroma's build
  script the NDK path where it looks. A missing port QMOD is now a warning.

### Added
- Vivify Quest Converter, a desktop app for Windows, Linux and macOS
  (`converter/gui`). It is the command-line converter in a window: drop PC
  bundles or map folders on it, then convert them all in turn. Each bundle's
  report, and what it was built for, is shown beside the queue. The options
  are the CLI's, with explanations. It uses the same library, and its output
  is byte-identical to `vivify-convert`'s. The Converter library workflow
  builds it as `VivifyQuestConverter-app-<platform>`.

### Changed
- Log relay uploads now deduplicate identical file contents with SHA3-256 against
  the active `LOGS` branch and within each request. A branch-side hash index avoids
  rescanning historical blobs on normal uploads and is maintained by 30-day retention.
  Fully duplicate uploads create no commit; mixed uploads store only new files.

### Fixed
- Log relay: back to deduplicating whole identical files. The line-level
  deduplication stored every distinct log line as its own file on `LOGS`.
  Three ordinary uploads already hold about 18,800 distinct lines, and GitHub
  stops listing a tree in full at 100,000 entries, after which every upload
  was refused. The first upload would also have converted all 534 stored
  logs, and opening an 11,000-line log took one GitHub request per line,
  both well past a Worker's request limit. Storage cleanup stays append-only
  (no forced history rewrite).
- Log relay: the SHA3 index no longer backfills existing logs on the first
  upload, which also took one request per stored log. Logs stored before the
  index existed are not deduplicated against; they leave with the 30-day
  retention.

## [0.15.44] - 2026-11-20

Not tried on a headset.

### Fixed
- 0.15.43 crashed the game the moment any screen effect ran: Lifelike at its
  first frame, Get Your Wish when its underwater effect starts, and every other
  map with a Blit (SIGABRT, std::terminate from CameraApplier::OnRenderImage).
  0.15.43's new GC handles were compared with `SafePtr::ptr()`, which throws on
  an empty handle instead of returning null, and the first effect frame always
  had an empty one. They are now compared through plain copies of what they
  hold.
- CameraApplier::OnRenderImage catches anything thrown inside it, logs it (at
  most five times) and draws that frame without effects. Unity calls it through
  il2cpp, where an escaping C++ exception ends the game.

### Notes
- The other crash reports in the same upload are in other mods: CustomJSONData's
  thread pool, BetterHaptics, and BSML / BeatLeader's modal views.

## [0.15.43] - 2026-11-19

Not tried on a headset.

### Fixed
- Lifelike crashed at its first frame (SIGSEGV, fault address 0x1cc, in
  BlitGuardEvaluate under CameraApplier::RenderEffects). The Flat-Screen
  Effect Guard's two 16 x 16 sample textures and its read-back texture, and
  the cached main/scratch effect textures, were held only as raw pointers in
  native memory, which the game's garbage collector does not see: it could
  free them while they were still in use, and the guard's next read-back
  touched freed memory. They are now held with GC handles.

### Notes
- The other crash in the same upload is in the Tracks mod's own loading
  (libtracks.so, InstallBeatmapObjectCallbackControllerHooks, at start-up),
  not in Vivify.
- 743 Aether on 0.15.42: the separate-eye eye images stepped 80% -> 60% -> 50%
  within two seconds of the rift (frames at 33-39 ms against a best of 8 ms).

## [0.15.42] - 2026-11-19

Not tried on a headset.

### Fixed
- Get Your Wish: the square in front of the window at 55 seconds. It is
  `CubeScreen (1)` in cube.prefab, the only object with CensorEffectMat
  (FX/CensorWorldSpace): a GrabPass quad with `_Pixelation` fixed at 0.0001
  and render queue 4000, which on the PC draws the scene behind it again and
  so shows as nothing. On the headset (2019 bundle, its
  UNITY_SINGLE_PASS_STEREO variant) it squeezed its screen copy into one half
  of the view with `unity_StereoScaleOffset`, as for PC single-pass stereo's
  double-wide image, and drew a broken, misplaced picture. Under the Quest's
  multiview each eye is a whole image, so two-eye shaders now read
  unity_StereoScaleOffset as (1, 1, 0, 0). With 0.15.40's grab orientation
  fix the quad shows the scene behind it, which is nothing, as on the PC.
- Two-eye pixel shaders written without UNITY_SETUP_STEREO_EYE_INDEX_POST_VERTEX
  read the per-eye camera matrices at the left eye's rows in both eyes (the
  compiler folds unity_StereoEyeIndex 0 in): the right eye projected with the
  left eye's matrices. Each eye now reads its own rows. (Get Your Wish's 2021
  bundle has this form of the same quad.)
- Converted copies are redone once (conversion version 33 -> 34).

## [0.15.41] - 2026-11-19

Not tried on a headset.

### Fixed
- Map saber trails still vanished while a geometry effect was on screen
  (0.15.35 did not fix it). A map trail's mesh is drawn by a
  SaberTrailRenderer that the trail instantiates at the scene root (or beside
  the game's own trail), not under the trail's object, so 0.15.35 registered
  an object with no renderer in it; and the trail's material is the
  renderer's own runtime copy, which the Separate-Eye Renderer did not know
  and so never gave its single-eye shader. Both are now registered.

## [0.15.40] - 2026-11-19

Not tried on a headset.

### Fixed
- Screen effects that read a GrabPass upside down: 743 Aether's shockwaves
  (Swifter/VFX/ShockwaveParticle, a square showing the view flipped) and Get
  Your Wish's window (FX/CensorWorldSpace, the scene behind it). Unity's
  ComputeGrabScreenPos, compiled for Direct3D, bakes the top-down grab
  convention into the bytecode as a multiply by (0.5, -0.5); the Quest's
  OpenGL grab is stored bottom-up. In passes that read a GrabPass texture,
  that constant now gets +0.5, as Unity's own OpenGL build of the shader has.
  Shaders that flip with _ProjectionParams.x (Aether's glass rocks) carry no
  such constant and are unchanged. Converted copies are redone once
  (conversion version 32 -> 33).
- The game's mirror (Lifelike's runway and water, luminescent's lake) turned
  and slid with the head. It draws its reflection once per eye from a head
  pose it works out itself; each half is now drawn from the eye's own view
  and projection, the ones the frame uses. Where the game's pose was already
  the eye's, nothing changes. The first draw of each level logs how far apart
  they were ("Vivify mirror: eye pose used for the reflection ...").
- 743 Aether's rift section ran at 25 fps on the Separate-Eye Renderer with
  the eye images left at 100%: with "Separate Eyes Follow Effect Resolution"
  on, the automatic size steps were off entirely. They now also apply in that
  mode below the Effect Resolution %, while Auto Effect Resolution is on (its
  default), and step 20% at a time while frames take twice as long as the
  level's best.

### Notes
- Lifelike's runway text: on the headset TextMeshPro builds it completely
  (911 characters, a 2888-vertex mesh, a sound SDF scale, the map's own shader
  and font), so the text itself is not what is missing. The runway surface
  under it is the game's track mirror, which the mirror fix above is about.

## [0.15.39] - 2026-11-19

Diagnostics only. Not tried on a headset.

### Added
- Separate-eye grab check: while the scene is drawn once per eye, every 2 s
  each eye logs what its own copy of each GrabPass texture holds right after
  it drew (`<name>__VivifyEye<N>`: which texture, its size, and whether it is
  that eye's own render target). Aether's glass rocks (Swifter/GlassTerrain,
  GrabPass "_GrabTexture1") smear and ghost only while the rift (a geometry
  effect) is on screen, which is exactly when the eyes are drawn separately;
  with the rift gone the rocks are fine. The rift itself reads no grab, there
  is no mirror in the map, and the game's bloom pre-pass draws only lights, so
  this records which of a stale grab or a grab read while being drawn into it
  is.

## [0.15.38] - 2026-11-19

Not tried on a headset.

### Fixed
- Aether ghosted from 1:48 to about 2:21, when the rift appears. Its Triangle
  Explosion is a geometry effect, so since 0.15.32 the Separate-Eye Renderer
  draws the scene once per eye there, and together with the glass rocks, the
  star and the bokeh blur the game held 33-37 fps (300 frames every 8-9 s in
  the log). The headset then shows each frame twice, shifted, and everything
  that moves ghosts. The eye images were always full size (1680x1760). Now,
  while the eyes are drawn separately and frames stay slow against the best
  the level has managed, the eye images step down 10% at a time, after a
  second of slow frames, to 50% at least. They step back up after 5 s at full
  speed, and a step up that turns slow again within 3 s stops further steps
  up for that level. Each change is logged ("Vivify separate-eye resolution:
  ..."). The picture is softer while it is lowered.

### Added
- "Separate Eyes Follow Effect Resolution" (Performance, off by default): the
  Separate-Eye Renderer's eye images use the Effect Resolution % instead of the
  automatic size.

## [0.15.37] - 2026-11-19

Diagnostics only; nothing that draws is changed. Not tried on a headset.

### Added
- Text check: a moment after a map prefab with world-space TextMeshPro text
  spawns, and again six seconds later, the log records what TextMeshPro built
  for each text: characters shown, the mesh's vertex count and bounds, the
  SDF scale it wrote into the glyphs (uv2), the object's world scale, the font
  asset (and whether it is dynamic with no source font) and the shader.
  Lifelike's runway text draws as something see-through on the Quest. The
  font, its atlas, the converted shader and the game's TextMeshPro all match
  the PC, so the next log has to show what is different at run time. Two
  leads it will settle: the text's parent grows from scale 0 over four beats
  (TextMeshPro writes the scale into every glyph), and three of its symbols
  (ϕ, λ, °) are missing from the map's font, which is a dynamic font asset
  shipped without its source font.
- Reflection check: the visual checks at 5 s and 30 s also list the scene's
  reflection probes (mode, refresh, resolution, position, cubemap) and the
  environment reflection. Lifelike's and Luminescent's water reflect from that
  cubemap (`unity_SpecCube0`), not from a mirror camera, and on the headset the
  reflection tilts with the head.

## [0.15.36] - 2026-11-19

Not tried on a headset.

### Fixed
- Get Your Wish: the window you fly through at 55 seconds was hidden behind a
  flat grey square. The window frame holds a world-space screen quad
  (`CubeScreen (1)`, shader FX/CensorWorldSpace) that shows the scene behind
  it through an unnamed `GrabPass {}`. That is what makes the window look
  transparent before the sky image fades in. The PC shader declares
  `_GrabTexture` as a plain 2D texture. On the Quest, with both eyes drawn
  at once, the screen copy is a two-layer texture (one layer per eye), and
  a 2D sampler bound to it reads nothing usable in OpenGL ES, so the quad
  drew grey. In two-eye shader programs, screen-grab textures declared 2D
  (`_GrabTexture` and every named GrabPass texture of the shader) are now
  read as the two-layer texture, at the layer of the eye being drawn. This
  covers normal samples, explicit-level, gradient and gather samples, and
  texel fetches. Converted copies are redone once (conversion version
  31 -> 32).

## [0.15.35] - 2026-11-18

Not tried on a headset.

### Fixed
- Aether's refractive glass rocks (Swifter/GlassTerrain) went flat and
  lagged, and its shockwaves (Swifter/VFX/ShockwaveParticle) became a tilted
  square showing the view upside down, once 0.15.32 started drawing geometry
  effects through the Separate-Eye Renderer. Both use a named GrabPass
  (`_GrabTexture1`), which Unity fills once per frame for the first object
  that uses the name, whatever camera draws it. The left-eye camera draws
  first, so the right eye refracted the left eye's picture, and the main
  camera's two-eye copy was a frame old. Each renamed shader copy now
  grabs into a texture of its own (`_GrabTexture1__VivifyEye0`, `...Eye1`,
  `...Mono`), so every camera refracts its own picture. Converted copies are
  redone once (conversion version 30 -> 31).
- Map saber trails vanished in every map while a geometry effect was on
  screen. The Separate-Eye Renderer draws each eye with single-eye shader
  copies, but only for renderers it knows about, and map trails were never
  registered: they kept their two-eye shader, which draws nothing in an eye
  camera. Trails are now registered like map sabers and note replacements.

### Notes
- 42-flux has "Use Windows Bundle For This Map" turned on, so Vivify converts
  its PC build instead of loading Aeroluna's own Quest build (which it
  downloaded). Its renderer keeps the normal frame on this map ("map uses
  mid-frame effects"), so the sabers, black frames, arrow-only notes and
  one-eyed shaders reported there come from the converted PC build, not the
  Separate-Eye Renderer. Turning the setting off for 42-flux uses the Quest
  build.

### Known
- Get Your Wish: a grey stand-in in front of the window at 55 s.
- Lifelike: the runway text draws as something transparent.
- Lifelike and Luminescent: water reflections are detached and tilt with
  the view.

## [0.15.34] - 2026-11-18

Not tried on a headset.

### Fixed
- A crash when a screen effect started on maps whose effects run once per
  eye (Aether's bokeh at 2 s, and two other levels in the 0.15.33 logs). All
  three crash reports point to the same place: the per-eye diagnostic added
  in 0.15.30 ("Vivify stereo effect eyes"), which crashed inside Unity while
  reading its small sample image back. The diagnostic is removed. It had
  already answered its question (Aether's effects come out right in both
  eyes).

## [0.15.33] - 2026-11-18

Not tried on a headset.

### Fixed
- 42-flux could not be played with the Separate-Eye Renderer on ("Map effects
  could not be prepared"). Its Sun/ShadedEclipse shader borrows a pass from
  Sun/Eclipse by name (`UsePass "Sun/Eclipse/DrawSphere"`). The renderer's
  per-eye shader copies rename every shader (`__VivifyEye0__/Sun/Eclipse`)
  but left that reference pointing at the old name. Unity could not resolve
  it, so it marked the copy unsupported, and that one shader blocked the
  whole map. UsePass references to shaders in the same bundle are now
  renamed along with them; references to Unity's built-in shaders are left
  alone. Converted copies are redone once (conversion version 30).
- Log uploads are more reliable. A request that fails with a server error
  (5xx), a rate limit or a dropped connection is retried up to three times,
  after 4, 12 and 30 seconds; before, the upload stopped at the first failure
  until the next map ended. Each request now carries at most 1.5 MB instead
  of 3 MB. Two uploads in the 0.15.32 logs failed with an HTTP 503 from
  Cloudflare, both carrying a large global log. When Cloudflare answers with
  its own error page, the log now records its error code and title instead
  of the start of the HTML. Nothing was lost before either: log offsets only
  move after a successful upload.
- Log relay: uploads failed with Cloudflare's "Worker exceeded resource
  limits" (HTTP 503; the 0.15.33 logs name it now). The relay hashed each
  uploaded file with SHA3-256 written in JavaScript, about 100 ms of CPU per
  1.5 MB, which is more than a Worker request is allowed. It now uses SHA-256
  from Web Crypto, which runs natively: about 5 ms for the same text. Index
  keys carry a `sha256:` prefix, so the existing SHA3 entries never match;
  logs stored before the switch are not deduplicated against, and the stored
  savings totals carry over. The `@noble/hashes` dependency is gone. Needs
  the relay redeployed (`npx wrangler deploy` in `tools/log-relay`).
- A per-eye shader copy that cannot run on the device no longer blocks the
  play button. The map plays with the normal renderer instead and the log
  says which shader it was, as already happened when a shader could not be
  converted.

## [0.15.32] - 2026-11-18

Not tried on a headset.

### Fixed
- Aether's wireframes still doubled and z-fought in 0.15.31, which also
  made them look much wider than they should. The 0.15.31 logs show these
  geometry shaders drawn through the native two-eye program ("scene route:
  native multiview"). On the Quest that program cannot give a geometry
  shader a correct second eye: without the right-eye copy one eye showed
  the other eye's view, and with it each eye showed both. Materials whose
  shader has a geometry stage now take the Separate-Eye Renderer's scene
  path, which draws each eye with a single-eye program, as tessellated
  materials already did. In Aether that is the wireframe ("Mawntee/Beat
  Saber Wireframe 3D-Noise") and "Swifter/TriangleExplosion". While one of
  them is on screen, the scene is drawn once per eye, which costs more, and
  anti-aliasing is off for the level. This needs the Separate-Eye Renderer
  on; without it they draw as before.

### Known
- Aether's yellow square and thin blue line near the end are not explained
  by the logs. Neither is a geometry shader, nothing fell back to a stand-in,
  and the screen effects are fine in both eyes. The two grab-pass shaders
  (Swifter/VFX/ShockwaveParticle, Swifter/GlassTerrain) read a two-eye
  image, which matches what is bound during play.

## [0.15.31] - 2026-11-18

Not tried on a headset.

### Fixed
- Geometry effects drawn twice in each eye, z-fighting (Aether). Since
  0.15.12, every geometry shader ran a second time to draw a copy into the
  right eye, for drivers that run geometry shaders for the left eye only.
  Drivers with EXT_multiview_tessellation_geometry_shader already run them
  once per eye, so on those each eye got its own copy plus the other eye's,
  in slightly different places on top of each other: one looked right, the
  other wrong, and they fought. The copy now only happens where the driver
  lacks that extension; elsewhere each eye draws its own once. Converted
  bundles are redone once (conversion version 29).
- Rendered replays drew no geometry or tessellation shaders (Yoi Okashi's
  grass, for example). The Replay mod's render camera draws one view into a
  flat texture, where the Separate-Eye Renderer stands down ("expected a
  stereo two-layer texture array"), so those materials kept shaders whose
  geometry or tessellation stages could not run there. The render camera now
  draws with the renderer's single-camera shader copies, as map-authored
  texture cameras already did. Those copies keep geometry shaders, and they
  now also translate tessellation wherever both eyes' copies did (Yoi
  Okashi: yes; Lifelike's grass: not yet, see 0.15.30). Needs the
  Separate-Eye Renderer on; the log says which way a replay render went.

## [0.15.30] - 2026-11-17

Not tried on a headset.

### Fixed
- Doubled strips at the top and bottom of the screen during post-process
  sections (Lifelike, Luminescent). Vivify's own effect and blit textures
  -- the per-eye temporaries, the mid-frame targets, the effect textures and
  the separate-eye targets -- now clamp at their edges. They used to keep
  whatever wrap mode they were created or pooled with, so an effect that
  shifts its UVs past the edge (VHS, glitch, warp, chromatic offset) drew a
  repeated copy of the far side of the picture where PC Vivify, whose
  temporaries clamp, draws the edge. Textures a map declares keep the wrap
  mode the map gave them.
- Triangle Tessellation no longer refuses a shader because one stage
  compiles a keyword the others do not. Lifelike's Bytesized/Grass has 16
  vertex variants (the extra 8 for GPU instancing) and 8 of every other
  stage; the pairing now leaves the instancing variants out and pairs the
  rest. Converted bundles are redone once (conversion version 28).

### Added
- A per-eye check for Aether's screen effects. Aether runs its bokeh and
  fade effects once per eye on the two halves of the native stereo picture.
  The flat-screen check only ever measured the left eye, so a dead right
  eye went unreported. Now, once per set of effects each level, both eyes
  are measured going in and coming out ("Vivify stereo effect eyes: ...").
  That shows which eye dies, and whether the effect or the scene feeding
  it is to blame. This is a diagnostic only; nothing is changed yet.

### Known
- Lifelike's grass still does not draw. With the pairing fixed, its hull
  shader is the next blocker: it works out a separate tessellation factor
  for each edge in fork and join phases, and the translator only handles
  hull shaders that use one uniform factor. That needs a general hull-shader
  translator, which is a larger piece of work. Luminescent has no geometry
  or tessellation shaders at all (all 18 of its shaders translate), so
  anything missing there is a different cause.

## [0.15.29] - 2026-11-16

Not tried on a headset.

### Added
- Grab-pass diagnostics. The scene-depth scan of a map's bundle now also
  lists the GrabPass textures its shaders use ("Vivify grab passes: ..."),
  and the 5 s / 30 s visual checks log what is actually bound to each one
  ("Vivify grab texture '_GrabTextureWater' at 5s: ..."): nothing, a 2D
  texture, or a two-layer array, with its size and MSAA.

### Investigated
- Get Your Wish's blue: the map has a single blit, `assets/ppunderwater.mat`
  (`nasafrasa/PPUnderwater`), at 166.7 s for 32 beats, animating `_Blue`
  from 0 to 1. Converted, it is a straight colour grade (red x(1-0.5*_Blue),
  green x(1-0.2*_Blue), more blue) with no depth reads; the translation
  matches the original. Blue in that window is the map's underwater effect;
  blue anywhere else does not come from this blit.
- Luminescent's water (`Silent/Clear Water`) has no reflection probe, camera
  or script in its bundle: its reflections and refraction come from a
  GrabPass (`_GrabTextureWater`), which the converted multiview shader
  samples as a two-eye array. Get Your Wish's reflections come from
  reflection probes, which work. Whether Unity's GrabPass on the Quest binds
  a matching texture is what the new diagnostic answers.

## [0.15.28] - 2026-11-16

Not tried on a headset. From the 0.15.26 logs uploaded on Nov 16.

### Fixed
- **Passing Memories crashed three times in a row** (and RSIH once on
  0.15.17) inside Unity's worker thread, right after a prefab with a realtime
  reflection probe spawned. Crash recovery recorded each crash, but with
  Crash Recovery Mode off nothing changed for the next play. Now, when a map
  goes down with realtime reflection probes on and nothing else to blame, it
  plays with them off next time -- with Crash Recovery Mode off as well, like
  the saber-trail guard. "Forget Crash Recovery" gives them back.
- Yoi Okashi logged "asset lookup miss" about 3000 times in one play: the map
  names a debris prefab (`_customnotedebris.prefab`) its bundle does not
  have. It falls back to the game's debris, as on PC; the miss is now logged
  once per level.

### Notes
- Yoi Okashi's separate-eye scene was drawn again on 0.15.26 (no "keeping
  normal frame" refusals).
- Five startup crashes in these logs are inside other mods' hook installation
  (MultiplayerCore, MetaCore, Replay; earlier unicode, NoodleExtensions,
  BeatLeader): the next mod to patch a function after Vivify's hooks faults
  writing to read-only memory. Not yet traced to a cause.

## [0.15.27] - 2026-11-16

Not tried on a headset.

### Added
- **Estimated Look** (Advanced, on by default). A material whose shader
  cannot run on the Quest used to get one plain opaque stand-in, so glows,
  glass, particles and grass all came out as solid flat surfaces. Vivify now
  estimates how each one was meant to draw from what the material still
  carries -- blend factors, Unity keywords, RenderType tag, render queue,
  depth write, emission and the shader's name -- and picks a stand-in of
  that kind: alpha-cut, alpha-blended or additive glow (opaque keeps the
  plain stand-in). Each choice and its reason is logged ("Vivify estimated
  look: ..."), with a count per level. The texture's tiling and offset now
  carry over to every stand-in too.

### Notes
- Shaders: every shader in the uploaded logs that has compiled programs now
  translates. The two left are empty in the maps themselves: Transmission's
  `Custom/Circle` and an unnamed shader in the war II contain zero programs
  in their Windows bundles, so they cannot draw on PC either; the estimated
  look is what stands in for them. PC Vivify (Aeroluna) has no shader
  fallback of its own -- it leaves everything to Unity.

## [0.15.26] - 2026-11-16

Not tried on a headset.

### Changed
- The two changes reverted in 0.15.23 are back, since the logs show Yoi
  Okashi's problem was the separate-eye renderer refusing an anti-aliased eye
  image (0.15.25), not either of them:
  - one folder per map in `ConvertedBundles/` (0.15.20); files 0.15.23 moved
    back up are moved into their map's folder again on first use, by
    renaming, with nothing converted again;
  - a map whose shaders the Separate-Eye Renderer cannot all convert plays
    with the normal renderer instead of blocking the play button (0.15.21).

## [0.15.25] - 2026-11-16

Not tried on a headset.

### Fixed
- **Yoi Okashi** (corrects 0.15.24's diagnosis: the map relies on its
  tessellation shaders). On 0.15.20 the Separate-Eye Renderer drew the map's
  scene, with its tessellated shaders, for thousands of frames. From Nov 15
  on (0.15.21, 0.15.22) every play logged "keeping normal frame: resolved
  cross-type texture copies are unavailable", so the separate-eye scene,
  and with it the tessellation, was never drawn. No Vivify change between
  those versions touches that check; it fails when the eye image is
  anti-aliased (MSAA), which the game's (or GraphicsTweaks') anti-aliasing
  setting decides. When MSAA is the only obstacle, the renderer now turns
  anti-aliasing off for that level and restores the setting when the level
  ends. The message now also names the eye MSAA and copy support values.

## [0.15.24] - 2026-11-16

Not tried on a headset.

### Fixed
- **Yoi Okashi**: the logs show its grass shader (`Roystan/Grass`) swapped
  for its tessellated build, because **Triangle Tessellation** was on. It
  was off when the map last looked right (0.15.20, Nov 14). Triangle
  Tessellation is now also a per-map setting (Map Settings), so it can stay
  on for Lifelike and be turned off for Yoi Okashi.
- The Replay mod was never detected: it registers as "Replay" and Vivify
  asked for "replay". Mod lookups now ignore case. This affected the replay
  recorder ("the Replay mod is not installed") and Vivify's Replay support
  since 0.15.19 (render camera, seek re-prepare, the Replay button).
- Send Logs uploads only the global log's own parts (`vivify_global.txt`,
  `vivify_global-p<N>.txt`). A copy named `vivify_global (1).txt` made the
  relay refuse every upload with http 400.

## [0.15.23] - 2026-11-16

Not tried on a headset.

### Reverted
Yoi Okashi to Warui Okashi, which rendered perfectly before, broke after
0.15.20/0.15.21. The two changes from those versions that affect rendering
are undone; logging, Send Logs, the settings changes and the replay
recorder stay.
- Converted bundles are flat in `ConvertedBundles/` again, as up to 0.15.19.
  Files in the per-map folders of 0.15.20 are moved back on first use, and
  the empty folders removed; nothing is converted again.
- A map whose shaders the Separate-Eye Renderer cannot all convert blocks
  the play button again ("Map effects could not be prepared"), instead of
  playing with the normal renderer.

## [0.15.22] - 2026-11-15

Not tried on a headset.

### Added
- **Replay recorder** (full build only; needs the Replay mod). Vivify records
  each single-player level to a BSOR replay in `Mods/bl/replays/`, where the
  Replay mod lists it next to the play button to watch or render. Nothing is
  uploaded and BeatLeader is not needed. Settings, under Advanced > Replays:
  - **Record Replays** (on): records when the Replay mod is installed and no
    replay is being watched or rendered.
  - **Record With BeatLeader** (off): BeatLeader saves its own replays, so
    with it installed Vivify records only when this is on.
  Cleared and failed plays are kept, and quits after 5 s of song; the newest
  10 per map, difficulty and mode are kept. Files are named
  `VivifyLocal-[practice-][fail-|quit-]<song>-<difficulty>-<mode>-<hash>-<time>.bsor`,
  using the "quit" flag the Replay mod reads. Watching and rendering use
  Vivify's existing Replay mod support (seek re-prepare, render camera).
- The recorder and BSOR writer are ported from the BeatLeader Quest mod
  (MIT, `licenses/beatleader-qmod-MIT.txt`). Left out: uploads, the
  BeatLeader account (replays are by "Player"), dance mode, multiplayer, and
  saber offsets (written as identity).
- `tools/replayformat`: a host test that reads the written layout back;
  Validate runs it as replay-format-tests.

## [0.15.21] - 2026-11-15

Not tried on a headset.

### Changed
- The conversion progress bar and the updater's messages are now at the top
  of the Vivify settings, under the version line, instead of under PC Maps.
- **Update Vivify** asks for a second press within 5 s when the build in use
  was installed in game with **Install Dev Build** or **Install Nightly**,
  since the stable release can be older. Installing a release clears this.
  A dev build installed before 0.15.21 is not recognised.
- A map whose shaders the Separate-Eye Renderer cannot all convert (seen with
  Transmission, 18 of 19) now plays with the normal renderer instead of
  having its play button blocked.

### Fixed
- Send Logs: a refused upload now logs the relay's reason and the file names
  it carried (an upload failed with a bare "http 400"); the relay names the
  file it rejects.
- The relay's tests (red on main since the fake GitHub API stopped recording
  `base_tree`).

## [0.15.20] - 2026-11-14

Not tried on a headset.

### Added
- **Send Logs** (Diagnostics, on by default). When the game starts with both
  Send Logs and **Debug Logging** on, what Vivify logged since the last upload
  is sent in the background to the log relay. The relay commits it to the
  repository's `LOGS` branch (its own branch, no history shared with `main`).
  It sends:
  - the new part of each global log file, up to 1.5 MB per file and 4 MB per
    upload;
  - the report, crash and recovery files.

  `LogUpload.state` remembers how far each file has been sent. Debug Logging
  is off by default, so only players who turn it on send anything, and the
  hover hint says the logs go public.
- **Log relay** (`tools/log-relay`): a Cloudflare Worker that holds the GitHub
  token, so the mod never carries one. It takes only Vivify's own log file
  names, at most 12 files and 4.5 MB per upload, one commit each. A build
  sends nothing until the repository variable `VIVIFY_LOG_RELAY_URL` holds
  the relay's address. Setup is in `tools/log-relay/README.md`, and
  `node test.mjs` there tests it against a fake GitHub API (in CI).

### Changed
- **Converted bundles are kept in one folder per map**:
  `Mods/Vivify/ConvertedBundles/<map>/`. Each map's folder holds the
  conversion and everything made from it: the blit, replay and donor builds,
  the separate-eye and triangle-tessellation builds, and the markers and
  proofs beside them. Files from earlier versions are moved into their map's
  folder the first time Vivify works out a converted path, by renaming, so
  nothing has to be converted again.

## [0.15.19] - 2026-11-14

Replays of Vivify maps with the Replay mod (BeatLeader replays): watching,
seeking and rendering to video. Worked out from the Replay mod's source, as
the logs alone did not show it. Not tried on a headset.

### Fixed
- **The replay button stayed greyed out on Vivify maps.** The Replay mod
  makes its button clickable only if the map's Play or Practice button is,
  and checks that once, one frame after the map is selected. On a Vivify map
  Play is still held at that moment ("Checking shaders", "Preparing
  shaders", converting), so the replay button stayed off. When nothing holds
  Play any more, Vivify now applies Replay's own rule again. A button Replay
  disabled on purpose (with its recording hover hint) is left alone.
- **Seeking in a replay corrupted the map.** Replay moves the song clock and
  sets the game's event cursor just before the new time, so none of the
  map's events in between are sent:
  - seeking forward skipped every prefab, effect and property change over
    that stretch;
  - seeking back left later objects in place.

  During a replay, a jump of more than 1.5 s forward or any jump back now
  sets the map up again at the new time, with every event up to it applied
  in order.
- **Map effects missing from rendered videos.** Replay renders through its
  own copy of the game camera, while the game camera draws only the UI.
  Vivify kept attaching the map's screen effects, scene depth, culling and
  HUD to the game camera, so none of it reached the video. While Replay
  renders, Vivify now uses Replay's render camera for all of that. The map's
  own cameras follow it too.
- **Map animations froze between frames of a render.** 0.15.17 stopped them
  once the song clock had not moved for a quarter of a second of real time,
  and a render frame can take longer than that. Now it is counted in frames.

### Changed
- **Per-map settings open in a window of their own.** Under This Map, press
  **Map Settings...**. The window lists them, each still going default, ON,
  OFF, with a Close button.
- **Advanced settings are grouped.** After **Show Advanced Settings**, each
  category is a closed button of its own: Shaders, Effects, Replays and
  Maintenance. Pressing one opens its settings and `[-]` closes them again.
- **Game Mirrors OFF keeps the surfaces.** In 0.15.18 it switched the game's
  mirrors off entirely, and Lifelike's runway is the game's track mirror, so
  the runway went missing. Each mirror now draws with the plain material the
  game itself uses when mirrors are off in its graphics settings, and only
  its reflection stops.
- **Triangle Tessellation turns the Separate-Eye Renderer on as well.** It
  only works inside that renderer, so on its own it did nothing, and
  Lifelike's grass, whose shader uses tessellation stages the converter
  cannot translate, stayed missing. Whether the grass then draws has not been
  seen on a headset.
- **Replay Render Mode is on by default** (new setting key). It only acts
  while Replay is rendering, and only prepares anything when Replay is
  installed. It is what lets Unity 2019 PC maps draw in a render: their
  converted shaders have no single-view programs otherwise.

### Not changed
- Some BeatLeader replays saved when quitting a map cannot be read ("End of
  input at <hashing>" in Replay's log). The file stops before its last part,
  which is what happens when the game goes down while BeatLeader is still
  writing it. Replays from failed and finished runs read fine.

## [0.15.18] - 2026-11-14

From logs_7 (0.15.17). Not tried on a headset.

### Added
- **Per-map settings**, under **This Map** in the settings, for the selected
  map. Each press goes **default** (follows the global setting, shown in
  brackets), then **ON**, then **OFF**, for this map only. The settings are:
  - Screen Effects
  - Flat-Screen Effect Guard
  - Map Sabers
  - Custom Note Visuals
  - Game Mirrors
  - Reflection Probes
  - Realtime Shadows
  - Scene Depth
  - AudioLink

  The geometry settings are left out, because they decide how a PC bundle
  is converted, and a conversion running for another map would pick up this
  map's choice. The per-level settings line in the log shows the values in
  effect, per-map ones included.
- **Game Mirrors** (per map): Off switches off the game's own mirrors while
  the map plays, which also stops their reflection cameras. That covers the
  floor and track mirrors, and map objects that use the game's mirror
  material, such as Lifelike's waterfall. The renderers come back when the
  level ends.

### Found in the logs, not changed
- **Mirrors and reflections that turn with the head** in Lifelike,
  luminescent and "you" ([#81](https://github.com/trail-b1az3r/vivify-quest/issues/81)).
  These are the game's own mirrors, which render on Quest only when
  GraphicsTweaks turns mirrors on, and Vivify does not change how they are
  drawn. **Game Mirrors: OFF** for those maps removes them until the cause
  is found.
- **Sweet Memories' TV.** Its material `broidk` points at a shader that is in
  neither the map's Quest bundle nor its PC bundle, so on the headset it is
  Unity's error shader. Vivify draws a plain grey stand-in. The glitch screen
  effects are ordinary effects (Screen Effects can be turned off for this map
  alone). The wireframe objects use a geometry shader.
- **743 Aether culled when looking right**: 0.15.17's guess was wrong. The
  log shows the game sets **no** per-layer cull distances
  (`per-layer cull distances: none`), so that change does nothing. The cause
  is still open.
- **Crash reports** (the 0.15.15 recorder worked): none of the three crashes
  was in Vivify's code.
  - At startup, inside the unicode mod's `late_load`.
  - In BSML's list view (`CustomListTableData::CellForIdx`) in the menu.
  - On one of Unity's worker threads, just after a map with Mochie water
    loaded, with nothing but Unity in the stack.

## [0.15.17] - 2026-11-14

From logs_6 (0.15.16) and the Quest build of 743 Aether. Not tried on a
headset.

### Fixed
- **743 Aether: objects culled when you look right.** No setting of Vivify's
  was culling there: the Quest Aether has no extra cameras and Field Of View
  was at 100%. The game gives its camera cull distances per layer, measured
  along the view direction rather than as a sphere. So an object off to one
  side counts as near while you look ahead, and goes out of range when you
  turn to face it. During a Vivify map with Far Culling at 0, those per-layer
  distances are now off, so only the far clip plane culls. They come back
  when the level ends. The game's values are logged once, so the next log
  shows whether this was it.
- **743 Aether: map saber trail missing.** That was 0.15.15's crash guard.
  Aether went down at 0 s in an earlier session, just after its trail was
  created at the start of the song, and the guard took the trail away for
  the next play. A trail created at the very start says nothing, since the
  whole map is set up in that same moment. In this log Fall Away and Dealer
  made their trails and played on, and no crash report was written for the
  Aether crash. That suggests the system ended the game (for example for
  memory) rather than a crash in Vivify's code. Only a trail created after
  the song has started is blamed now, and the entries 0.15.15/0.15.16 wrote
  are ignored, so Aether has its trail back.
- **Update Vivify: "the game did not say where Vivify's library is".** The
  mod loader does not give that path. It also runs a copy of each mod, made
  at every launch from `Modloader/mods` on the SD card, so the file to
  replace is that SD card one: replacing the running copy would have been
  undone at the next start. The updater now replaces
  `Modloader/mods/libVivify.so` directly.
- **743 Aether: the stars on the sabers flicker.** Animators and particle
  systems in a map's prefabs were run at the song time gained divided by
  the frame time, recomputed every frame. The song clock follows the audio,
  so that ratio jitters, and every animated object in a map sped up and
  slowed down with it. They now run at the song's steady rate, or 0 while
  paused or stopped. This may also be the flickering rocks later in the PC
  Aether. Neither is confirmed.

### Changed
- **Fall Away's HUD is drawn nearer.** Just before the camera draws, the
  map's head-following text on layer 17 is pulled to 70% of its distance and
  scaled by the same 70%. It looks the same size and sits nearer, in front of
  the notes.

## [0.15.16] - 2026-11-13

Not tried on a headset.

### Fixed
- **Updater: only "Latest" in the version list, and every install said the
  release could not be found.** The download library percent-escapes a URL
  unless told not to, so GitHub got `releases%3Fper_page%3D100` and refused
  it. That broke the version list, Update Vivify, Install Nightly and Install
  Chosen Version. URLs now go out as written. The messages name the site
  rather than the whole URL, which goes to the log.
- **Settings list pushed far to the right after pressing an update button.**
  The status line had no width limit, and a long word with nowhere to break,
  such as that URL, widened the whole list. It now wraps within the list.
- **Settings moved a tab's width to the right**, as asked.
- **Map sabers flickering (743 Aether).** Saber mods and the game's own trail
  switch their renderers back on, and Vivify re-hid them only every half
  second, so both sabers drew in the same place in between. Renderers already
  known to be hidden are now kept hidden every frame. The half-second sweep
  still finds new ones.
- **Field Of View % did nothing.** It applies only during Vivify maps. On top
  of that, the projection was set once, and the headset's runtime can hand the
  camera its own projection again each frame. It is now set every frame. Half
  a second into a map, the log says whether the headset **kept** the widened
  projection or **replaced** it, so if it still does nothing that line says
  why.
- **Culling with a wider field of view.** The culling frustum was the left
  eye's, widened a fixed quarter, which leans left and could cut off the right
  edge of the right eye. It is now the union of both eyes' views, with a small
  margin.
- **Objects culled from a map's own cameras at the edge of the view.** Those
  cameras culled with the headset camera's single, centred projection, which
  is narrower than either eye at the outer edge. They now use both eyes' view.
  Whether this is what hides 743 Aether's wind lines when you look right is
  not confirmed.

### Not fixed (needs a log of 743 Aether on this version)
- 743 Aether: the lag and the too many lines on the last note before the
  pause after the wireframe section, and the second part of the short tunnel
  after it that is missing.

## [0.15.15] - 2026-11-13

From logs_5 (0.15.14). Not tried on a headset.

### Fixed
- **Fall Away, WHY'S THIS DEALER and 42-flux crashing.** In every crash, the
  game went down within a frame of the map's own saber trail being created:
  - Fall Away and 42-flux at the start, where theirs goes on;
  - Dealer at 29 s, half a second after its screen effect, when its sabers and
    trail go on.

  Maps without a trail of their own played (Through The Screen, Yoi Okashi,
  Heartbeat). It began with 0.15.9, the first version that actually drew the
  map's trail: before that it was hidden along with the other saber renderers.
  The logs do not show which call inside the trail fails, so this release:
  - **Records when a map trail is created.** If the game goes down within a
    few seconds of it, the map plays without its own trail next time, and your
    own trail stays. This applies even with Crash Recovery Mode off, because
    without it the map crashes every time. **Forget Crash Recovery** in the
    advanced settings gives the trail back.
  - **Writes every log line to disk as it is logged** for 10 s after a map
    trail is created.

  So such a map crashes once more, and plays after that.

### Added
- **Native crash report.** When the game takes a fatal signal, Vivify writes
  `VivifyCrash.new` before the game's own crash handling runs. It holds:
  - the signal and fault address;
  - a walk of the stack as library + offset, which the release library's
    symbol table turns into function names;
  - the last 40 Vivify log lines, including any still in the buffer.

  The next launch copies it into the global log and appends it to
  `VivifyCrash.txt`. The signal is then handed on to the game's own handler,
  so the crash itself goes as before. A crash report from Fall Away, Dealer or
  Breezer would name the call that fails.

### Not fixed
- **Breezer** went down in the menu after it was selected, before the level
  loaded, with nothing in the log to say where. The crash report will say.
- **Dealer's yellow screen** when its effect starts: the effect's output was
  not flat (the flat-screen guard saw three or more colours), so the guard
  left it on.

## [0.15.14] - 2026-11-13

The mod itself is unchanged apart from file paths (below), and not tried on a headset.

### Added
- **The converter as a standalone library** (`converter/`), for other Beat Saber
  Unity projects and tools. It builds from the mod's own converter sources, so
  it converts exactly as the mod does on the headset. It comes in four forms:
  - **Unity Editor package**: **Vivify > Quest Converter** converts a PC bundle into
    `bundleAndroid2021.vivify` from inside a map's Unity project, and
    `VivifyQuestConverter.ConvertForQuest(...)` does the same from a build script.
    A map that ships that file needs no conversion on the headset.
  - **Command-line tool**: `vivify-convert`.
  - **C API**: `vivify_convert.h`, usable from any language with a C FFI.
  - **CMake target**: for `add_subdirectory`.
- **Converter library** workflow: builds the library for Windows, Linux and macOS,
  runs a smoke test of the C API on each, and assembles the Unity package as an
  artifact.

### Changed
- On Windows, the converter now opens and writes file paths as UTF-8, so a
  folder name with non-ASCII characters works there as well. Android builds
  are unaffected.

## [0.15.13] - 2026-11-13

Not tried on a headset.

### Added
- **Update Vivify** (Settings > Updates): downloads the newest release from
  GitHub and installs it for the next start of the game. Before it replaces
  anything it checks that every mod the new build depends on is installed at
  a version it accepts, and says which one is not. Mod managers go on showing
  the old version number until they reinstall the mod.
- In the advanced settings, under Maintenance:
  - **Install Nightly**: the rolling nightly pre-release.
  - **Install Dev Build**: the newest build of main, fetched through
    nightly.link.
  - **Converter Version**: a list of releases from 0.13.5 on, and **Install
    Chosen Version**. The converter is part of the mod, so choosing an older
    converter installs that whole version of Vivify (the oldest release
    available is 0.14.5).
- **Field Of View %** (Performance, 100 to 150): during Vivify maps, both eyes'
  views are widened by this much, the way a flat game's FOV slider works, so
  effects at the edges of a narrower headset's view come into it. Culling is
  widened to match, and Offscreen Culling is off while it is above 100. The
  world no longer moves exactly with your head above 100, which some players
  find uncomfortable.
- The build workflow takes a release title (`release_name`), for releases
  such as "Vivify 0.15.8 - full".

## [0.15.12] - 2026-11-12

Converted maps are reconverted once (conversion version 25). Not tried on a
headset.

### Fixed
- **Geometry-shader effects in the right eye** (grass, 743 Aether's
  sparkles, wireframes). Reported: what they draw in the left eye is right;
  the right eye had nothing. The Quest's driver runs a geometry stage once,
  for the left eye, and sends its output there only. The stage now runs a
  second time, which moves each vertex from the left eye's view into the
  right eye's and draws it there. Every program of Yoi Okashi, 743 Aether
  and Through The Screen links under glslang with it. New advanced setting
  **Geometry Effects In Right Eye** (on); turn it off if these effects look
  doubled.
- Kept from 0.15.8 to 0.15.11: particle systems without GPU instancing,
  saber lights off, map trails, and the rest.

### Not changed
- **The z-fighting** that was seen: where it shows is not known yet. Raising
  the shadow bias of a map's lights was tried and is not possible: the
  game's build of Unity has no bias setting on lights.

## [0.15.11] - 2026-11-12

Converted maps are reconverted once (conversion version 24). Nothing here is
tried on a headset.

### Fixed
- **Geometry-shader effects in one eye, or not at all** (grass, 743
  Aether's sparkles, Lifelike's grass and text lines). The Quest's driver
  runs a geometry stage in two-eye rendering, but only sends its output to
  the eye the stage names, and since 0.15.1 the converter had it name none,
  which the driver reads as the left eye. The stage now names the eye the
  program computes for itself, which has been the right one since 0.15.4.
  All 417 programs of Yoi Okashi and 743 Aether still link under glslang.
  "Geometry Effects In Both Eyes" is now **Flat Geometry Effects**, off by
  default: drawing these effects without their geometry stage made some of
  them disappear.
- **Effects run once per eye could crash the game.** They copied each eye
  in and out with a raw texture copy, which requires both sides to match in
  size and format exactly. They now copy with a draw.
- **Fall Away's HUD text** is shown directly again, as in 0.15.5, alongside
  the filmed overlay.

### Changed
- **Flat-Screen Effect Guard**, as asked: every 2 seconds while a screen
  effect is on, the view coming out of the effects is measured in 16 blocks.
  If they are all one colour or only two, every screen effect is switched
  off for the rest of the level. It does not trigger when the view going
  into the effects was already that plain (a dark or empty scene).

### Not changed
- **Mirrors.** Neither 743 Aether nor Get Your Wish ships a mirror object
  or material; what shows is the game's own environment mirror. Why the map
  does not hide or replace it on the Quest is not found yet.

## [0.15.10] - 2026-11-12

From reports on 0.15.9. Nothing here is tried on a headset.

### Fixed
- **A map's screen cameras and reflection probes drew prefabs placed at the
  start of the level as nothing.** The single-view shaders those cameras need
  load in the background and land just after the level starts; prefabs
  already spawned by then were never given them. They are now, when the
  shaders arrive. This is why Get Your Wish's water kept reflecting only part
  of the scene, and why the camera that films Fall Away's HUD filmed nothing.
- **Fall Away's HUD with the map's Windows bundle.** In the converted map the
  overlay effect's two-eye code passes the screen through without the HUD
  texture. The mod now compares a converted map's two-eye and single-view
  builds, finds effects like this, and runs them once per eye with the
  single-view code.
- **Kitchen Gun: a white flash where the screen should freeze.** The freeze
  copies the screen into a texture the map declares; a two-eye program draws
  nothing into such a texture, so it stayed blank. Maps that declare screen
  textures or create cameras now get the single-view build automatically (it
  was the opt-in "Blit Fix For Screen Textures").
- **Controllers buzzing at random (a likely cause).** Map prefabs keep the
  colliders Unity puts on every primitive. Colliders on a map's scenery are
  now switched off, as they already were on note and saber prefabs. That also
  takes animated colliders out of the physics step.

### Added
- **Foveated Rendering** (Performance; 0 = the game's own setting, 1 to 4).
  Uses the headset's own foveation during Vivify maps, so the edges of your
  view cost less; the system knows each Quest model's lenses, and follows the
  eyes on a headset that tracks them. Screen effects are not affected by it.

### Changed
- The settings list is narrower, with room on both sides.

### Not changed, and why
- **Pre-rendering a map before playing** is not possible in VR: every frame
  depends on where your head is at that moment. What can be done ahead is
  already done: converting the map and, with Prepare Shaders Before Playing,
  compiling its shaders.
- **Geometry-shader effects (743 Aether's sparkles, Lifelike's grass and
  text lines)**: the Quest's GPU cannot run that shader stage in its two-eye
  rendering. They are flat or missing, in both eyes, with "Geometry Effects
  In Both Eyes" on. Drawing only those objects once per eye is a larger piece
  of work that has not been attempted.
- **Breezer's screen going one colour, Aether's mirrors, Get Your Wish's
  window, Lifelike's piano**: not found from the map files alone.

## [0.15.9] - 2026-11-11

From the logs of 0.15.8 build 2 (`logs_4`). Converted maps are reconverted
once. Nothing here is tried on a headset.

### Fixed
- **Map effects and trails that silently went missing (Fall Away's HUD).**
  The mod keeps a table of a map's assets, which Unity does not count as a
  use. The clean-up it runs after loading a map's single-view shaders (since
  0.15.3), and in crash recovery mode, destroyed every asset used by nothing
  in the scene: a material only a screen effect or a saber trail uses. The
  log shows Fall Away's HUD overlay material loaded, then "missing" when its
  effect started. Assets in the table are now kept until the bundle unloads.
- **Saber lights from another mod, on converted maps.** The logs show two
  point lights of intensity 1000 with soft shadows in every level, one per
  saber. The game's own shaders ignore them; a converted PC map's shaders
  are lit by them, their shadows flicker on every surface, and each one costs
  six extra passes over the scene every frame. They are now switched off
  while a Vivify map plays. New setting **Saber Lights On Map Objects** (off)
  keeps them.
- **Map sabers and trails lost after pausing.** 0.15.6's check that the
  map's saber is on screen ran while the pause menu had the sabers switched
  off, decided the map's saber could not be shown, and gave your own saber
  and trails back for the rest of the level. It no longer judges a saber the
  game has switched off.
- **Invisible map trails.** The map's trail took its colour from the game's
  own trail, which a custom saber mod makes transparent to hide it. It now
  takes the saber colour from the game's colour manager. The map trail's own
  renderer is also never hidden along with other mods' saber parts.
- **Grass and other geometry-shader effects in one eye.** 0.15.8 build 2's
  declaration changed nothing on the headset: its driver cannot run a
  geometry stage for both eyes. New setting **Geometry Effects In Both Eyes**
  (advanced, on): those effects are drawn without the geometry stage, flat
  but in both eyes. Off gives the full effect in the left eye only.
- **Heartbeat's black tunnel (an attempt).** Its Quest shader declares its
  step count as an `int`; the material holds it as a float, which OpenGL ES
  does not load into an int uniform, so it would raymarch zero steps. Such
  values are now also set as integers. The log names each one.
- **Auto Effect Resolution** only steps while a screen effect is on. In
  Heartbeat it dropped to 40% with no effect running.
- **Settings list** moved slightly right; it sat off the left edge.

## [0.15.8 build 2] - 2026-11-11

Same version, rebuilt. The menu and logs say "0.15.8 build 2". Converted maps
are reconverted once (conversion version 23). Nothing here is tried on a
headset.

### Fixed
- **Grass and other geometry-shader effects in one eye (Yoi Okashi to Warui
  Okashi).** A two-eye program with a geometry stage is only valid if the
  geometry shader declares the view count too
  (`EXT_multiview_tessellation_geometry_shader`). Ours did not, so it drew in
  the left eye or not at all. It declares it now, where the headset's driver
  has the extension; where it does not, nothing changes.
- **743 Aether's clouds and fog in one eye.** They are mesh particle systems
  with GPU instancing on, which Unity draws through shader variants the
  converter leaves out. Particle systems of a converted map now draw without
  GPU instancing, through the variant that is converted.
- **Map saber trails overridden by Custom Models' trail.** Custom Models puts
  its trails under its own saber model, beside the game's, and a trail turns
  its renderer back on a few frames after it starts. When a map replaces the
  trail, other trails under the whole saber are now hidden, and kept hidden.
- **Water reflections (Get Your Wish).** A reflection probe draws one view
  at a time, where a converted map's two-eye shaders draw nothing, so the
  water reflected only the notes. A map with realtime probes is now prepared
  like one with screen cameras, and its single-view shaders are used while a
  probe renders. As with those cameras, this takes effect from the second
  time the map is selected.
- **Fall Away's HUD.** 0.15.5 showed the map's head-following text directly;
  that text is only meant to be filmed by the map's own camera, and shown
  directly it sat in the wrong place and hid note bodies behind it. That is
  undone. The filmed HUD is laid over the screen by an effect whose two-eye
  program leaves the HUD texture out; such an effect now runs its one-eye
  program once per eye, so the overlay shows in the headset.

### Performance
- **Reflection probes refresh about once a second**, not continuously. One
  face a frame was still an extra pass over the scene every frame for each
  probe, since 0.15.3. "Full Reflection Probes" keeps the map's own rate.

### Not fixed
- **743 Aether lagging when you look down at the platform.** The platform's
  gemstone shader is heavy per pixel and fills the view from there; nothing
  in this build changes that.
- **Heartbeat's second tunnel is black.** It is drawn by the map's own
  Quest-built shader (`PoofShaders/AudioPortal/World_PC`), which Vivify does
  not convert or alter; why it comes out black on the headset is not known.
  Turning on This Map > Use Windows Bundle for it makes the mod use its own
  conversion of the PC shader instead, which may behave differently.
- **Luminescent's water** was not looked at separately; if it uses a
  realtime reflection probe, the probe fix above applies.

## [0.15.8] - 2026-11-11

### Fixed
- **Screen effects now get the right screen size (`_ScreenParams`).** A
  likely cause of Breezer going one colour when its backrooms start: its VHS
  effect snaps its sampling to a grid of screen pixels, using a built-in
  value that only a camera's own setup writes. When the effects run, that
  value is whatever the last camera to render left behind; if that was a
  camera drawing into a small texture, the whole view samples a few points,
  or one. The mod now sets it to the size of the picture the effects work
  on. The "Vivify Blit check" log line records what the value was before.
  - Not confirmed on a headset. Why's This Dealer's effect does not use this
    value, so its yellow screen has a different cause, still unknown; the
    Flat-Screen Effect Guard (0.15.7) and its log line are for that.

### Notes
- **Breezer's bombs that should look like notes.** The map builds each one
  from a bomb and two fake notes on tracks: one shows only its body, the
  other only its arrow (its body dissolved, turned 180 degrees), and the
  bomb itself is dissolved. Seeing two whole notes stacked means the
  per-track `dissolve` / `dissolveArrow` are not being applied to notes that
  sit on two tracks at once. That is done by Noodle Extensions and Tracks,
  not by Vivify, and nothing in Vivify touches it. No change here.

## [0.15.7] - 2026-11-11

### Added
- **Flat-Screen Effect Guard** (Performance section, on by default).
  Reported: a map's screen effect turns the whole view one colour, and the
  map is only playable with Disable All Blits on (Why's This Dealer goes all
  yellow).
  - While a screen effect has been on for a second or more, the mod samples
    the picture going into the effects and the picture coming out, at 1 s,
    2 s and 3 s.
  - If all three show a normal picture going in and one flat colour coming
    out, that effect is switched off for the rest of the level, so the map
    can be seen and played. A flat black or white is left alone: that is a
    fade.
  - The first sample of each effect is written to the log ("Vivify Blit
    check"), with the colours in and out and the screen texture's size.
- This treats the symptom. In Why's This Dealer the effect itself is
  translated correctly: it paints everything brighter than a very low
  threshold flat yellow, so the cause is in the picture it is given on the
  Quest, which is what the log line measures. Not tried on a headset.

## [0.15.6] - 2026-11-10

### Fixed
- **Use Map Sabers made sabers invisible.** 0.15.4 hid everything else
  under the saber whenever a map's saber was applied. With a custom saber
  mod the map's model was not being drawn, so nothing was left. Now the
  mod checks that the map's model is really on screen before hiding
  anything:
  - renderers of the map's model that another saber mod switched off are
    switched back on;
  - if the game's model object is switched off or scaled to nothing, the
    map's model moves onto the saber itself;
  - if the map's model still cannot be shown, your own saber stays visible.
  The log says which of these happened ("Vivify saber: ..."). Not tried on
  a headset.

## [0.15.5] - 2026-11-10

### Fixed
- **Fall Away: the on-screen text (HUD) was missing.** The map's headset HUD
  is text that follows your head, on layer 17. The PC headset camera draws
  that layer; the Quest game camera leaves it out, so the text was never
  drawn. The main camera now draws the headset-only layers a map's prefabs
  use (17, and the layers PC mods use for headset-only objects: 7, 21, 24,
  26), for that level only.
  - The map also films a second copy of the text for an overlay effect
    (`Aeroluna/OverlayUITex`). In a headset that effect passes the picture
    through unchanged, on PC as well; it is for the desktop view. Read from
    the map's PC and Quest shaders.
- **RSIH: the "TV switching off" effect at the end.** Its shader
  (`Custom/RetroTVShutdown`) has no two-eye program in the map's Quest
  bundle, and a one-eye program draws nothing into the two-eye screen
  texture. A screen effect whose Quest shader is one-eye only now runs once
  per eye. The bundle scan at selection finds these shaders.
- Neither is tried on a headset. The log names the layers added and the
  effects run per eye.

## [0.15.4] - 2026-11-10

Converted maps are reconverted once (conversion version 22).

### Fixed
- **Shaders with a geometry stage gave both eyes the left eye's view.**
  Reported as a shader's base layer showing in one eye and the lines drawn
  over it in the other. In a single-pass stereo shader with a geometry stage
  (wireframes, grass, extruded lines), the vertex stage reads the eye from the
  instance ID and the geometry stage routes it. 0.15.1 taught the shader
  translator to rebuild that instance ID per eye, but the converter never
  told the translator which programs needed it, so the fix did not run in any
  converted bundle. It does now. A new converter test covers it.
  - Not tried on a headset. If a map still shows one layer per eye after it
    reconverts, the map's name and a log with Debug Logging on will pin it.

### Added
- **Hover hints in the settings menu.** Point at a toggle, a number setting
  or a button and a sentence or two says what it does.
- **Use Map Sabers** (Gameplay, on by default).
  - On: sabers a map brings replace yours, including a custom saber mod's
    model, which is now hidden wherever it sits under the saber and kept
    hidden if the mod builds it late. The map's model is attached to the
    saber itself, so a trick mod that throws or spins the saber moves the
    map's model with it.
  - Off: you keep your own sabers and trails on every map.
  - Sabers that another saber mod builds without the game's own setup are
    now found when a map assigns a saber. Before, the map's sabers were
    ignored on them.
  - Read from the sources of the Quest trick mod (it moves the saber's own
    transform). Not tried on a headset.

## [0.15.3 build 2] - 2026-11-05

Same version, rebuilt. The menu and logs say "0.15.3 build 2".

### Fixed
- **Settings texts that change showed nothing**: the PC Maps conversion
  progress, the This Map row and the logs line. Since 0.15.1 these texts had
  word wrap and an ellipsis on a box of zero height. BSML's settings list does
  not size its children's heights, so TMP cut every line away. The box now
  gets its height, and text that does not fit is drawn instead of hidden.
- **Conversion progress bar**: Convert All PC Bundles shows a bar, a
  percentage, the count and the map being worked on. The last status is kept,
  so it shows again when you reopen the menu.
- **Use Windows Bundle looked like it did nothing**: with no Vivify map
  selected it could not do anything, and the hint saying so was invisible
  (above). The row now says plainly that no Vivify map is selected (pick one,
  with a difficulty that needs Vivify). For a selected map it shows the map
  and which bundle it uses, and the button reads on, off, or "-".

### Removed
- **The test map**: Settings > Test Vivify, `testmap/`, the Build Test Map
  workflow, and the QMOD's test map file (and the `fileCopies` packing added
  for it). The 0.15.2 entry below describes what was removed.

## [0.15.3] - 2026-11-05

Fixes from the newer reports on
[#102](https://github.com/trail-b1az3r/vivify-quest/issues/102).

### Fixed
- **Map objects that never appeared (Get Your Wish's lyrics and more).**
  Offscreen Culling froze an animator while everything it moved was out of
  view. Maps often animate things *into* view, from scale 0 or from a
  renderer that starts disabled; such an object was never seen, so it never
  moved. The tester found the lyrics and other elements only with culling off.
  Offscreen Culling is now off by default, under a new setting key so
  everyone's saved "on" resets once, and labelled "(can hide objects)".
- **Get Your Wish's water reflected only the notes.** Its water reflects the
  map through a realtime reflection probe, and 0.15.1 had turned map probes
  off to stop the start-up crash. Probes are allowed again by default, in a
  reduced form: at most 128 px, no HDR, one cube face per frame instead of all
  six (about 1/70 of the cost of that map's 512 px HDR probe). **Full
  Reflection Probes** turns the reduction off. Crash recovery mode still turns
  probes off for a map that went down.
- **Through The Screen: no sabers on the TV, a flat white floor, a black
  finale screen.** All three are drawn by the map's own cameras, which render
  into textures one view at a time. A converted map's shaders, on 2019-built
  bundles like this one, only hold two-eye (multiview) programs, which draw
  nothing into a single texture. The floor's lighting comes from such a camera
  (`LightMeshCam`). Now:
  - such a camera draws the map with single-view twins of its shaders, taken
    from the map's single-view companion build and swapped in only while that
    camera renders;
  - the first time a map's prefabs bring texture cameras, Vivify leaves a
    marker beside the converted map; from the next selection on, the
    companion is prepared with the prefabs' shaders included, in the menu, and
    the prefabs are let go straight after;
  - new advanced setting: **Single-View Map Cameras** (on by default). Not in
    Lite.

- **Auto Effect Resolution** (Performance, on by default). Final Slaughter
  ([#100](https://github.com/trail-b1az3r/vivify-quest/issues/100)) runs a
  three-pass full-screen effect at full resolution on top of a depth pass for
  most of the song. The Quest falls behind, its frame synthesis fills the
  gaps, and notes look like they stop and slide back and forth. When frames
  stay well above the best this level has managed, map effects step down 10%
  at a time (to 40% at least), and back up when there is room again.
- Fixed the 0.15.3 build failing to link (reflection probe enum constants).

### Not fixed yet
- Get Your Wish's mist blocking the doorway at 0:55, and a map ("scaredTHIN"?)
  that blinds until paused: these need the map name or a log.

## [0.15.2] - 2026-11-04

### Added
- **Crash recovery mode.** While a Vivify map plays, a small marker file
  records the map, a heartbeat every 5 s, and each screen effect (Blit) as it
  starts. On the next launch, a map counts as having gone down if:
  - the game crashed or was closed while the map played, or
  - you left the map from the pause menu within a minute of an effect
    starting, and the game was restarted within 90 seconds of that. This is
    what happened with 743 Aether's intro bokeh in 0.15.1.

  Such a map goes on a recovery list (`RecoveryMaps.txt` beside the logs).
  The next time it is played, it runs in recovery mode:
  - unused assets are unloaded and memory collected before it starts;
  - textures load at half resolution (a quarter of the memory), put back
    when the map ends;
  - map effects render at half resolution or less;
  - the effect that was starting when it went down is skipped, and the log
    says so.

  A Quest app cannot be given more memory than the system allows; this is how
  a map gets more room instead. New advanced settings: **Crash Recovery Mode**
  (on by default) and **Forget Crash Recovery** (clears the list). Not in
  Lite. Host tests cover the cases (`tools/recovery`, run in CI).

- **Test Vivify: a test map made for this port** (`testmap/`; removed in
  0.15.3 build 2). It is a PC
  Vivify map to play and to check a dev build against, set to Mud Flow's *The
  Sense of Me / Chemicals*. You stand in a car driving through rain at night;
  at the switch to *Chemicals* the drive gives way to a shore at dusk, with an
  original character sitting by the water. It covers:
  - prefabs and their removal, and render settings (fog, ambient, skybox);
  - a particle system, plus material and global property animation;
  - a geometry-shader glow along the edges of the view;
  - custom notes, debris and sabers with a trail;
  - two screen effects (Blit).

  Every shader is written for single-pass instanced stereo, as PC maps are.
  The Unity project builds every mesh, material and prefab from code, and a
  new workflow (`Build Test Map`) exports the bundle with Unity 2021.3 once
  the Unity license secrets are set (`testmap/README.md`). `build.yml` packs
  the latest built map into the full QMOD. **Settings > Diagnostics > Test
  Vivify** installs it as a custom level. The song is a commercial track and
  never ships: the map plays your own .ogg copy
  (`Mods/Vivify/TestMapSong.ogg`).
- QMODs can now carry `fileCopies` (`scripts/createqmod.ps1`; removed in
  0.15.3 build 2).

### Notes on the 0.15.1 logs
- Burning Sands and Get Your Wish no longer crash at the start: both played
  to the end with realtime reflection probes off.
- 743 Aether froze as its intro bokeh effect started (2 s in), and Why's This
  Dealer froze as its post-process effect started (28.7 s in). Both shaders
  convert, compile and link cleanly, and other maps' effects ran in the same
  sessions, so the cause is not known yet. Recovery mode skips those effects
  the next time after a freeze.

## [0.15.1] - 2026-11-04

### Fixed
- **Grass and other geometry-shader effects drew in one eye only.** In a
  single-pass stereo shader with a geometry stage (grass, fur, screen
  particles), the vertex stage reads the eye from the instance ID and passes
  it on, and the geometry stage writes the layer. The translator only rebuilt
  the instance ID for vertex stages that write the layer themselves. So both
  views got eye 0, and the geometry stage's `gl_Layer = 0` sent every
  primitive to the left eye. That is the one-eye grass, and objects that sit
  doubled and offset between the eyes. Now the instance ID carries the view
  in these vertex stages too, and the geometry stage's layer write goes to a
  dummy under multiview.
- **Geometry shaders that read the eye back now translate.** They were
  refused before, which left the shader on DirectX: nothing drew. This covers
  [Through The Screen](https://beatsaver.com/maps/43a5d)'s ParticleScreen and
  Visualizer, and 743 Aether's effects. Every program of Through The Screen,
  Get Your Wish, Lifelike and YOU now compiles and links (vertex, geometry and
  fragment stages together) under glslang.
- **Through The Screen was "a tiny square".** Its prefabs bring five cameras
  that render into small textures for its in-world screens (256×224, 128×128,
  32×32 and others). The map leaves them set to both eyes. On the Quest's XR
  rendering, a camera with an eye set is an eye camera. These drew into the
  headset view instead of their textures, at the texture's size, so the map
  showed as a small square in the corner and its screens stayed empty
  ([#102](https://github.com/trail-b1az3r/vivify-quest/issues/102)). A camera
  in a map prefab that renders into a texture is now set to no eye, so it
  draws into its texture as it does on PC. It is logged as `Vivify prefab
  camera ...`. One limit: this map's PC bundle is a Unity 2019 build, whose
  converted shaders have only two-eye (multiview) programs. Converted objects
  seen through such a camera still draw nothing in its texture; the game's
  own objects do draw.
- **Get Your Wish and Burning Sands crashed at the start of the level.** Both
  turn on realtime reflection probes at time 0 and spawn probes. A realtime
  probe renders the scene six more times into a cubemap. Get Your Wish's
  probe is 512 px HDR and re-renders every frame. Realtime reflection probes
  are now off on Vivify maps by default (new advanced setting **Map
  Reflection Probes**). Probes keep the skybox or a baked cubemap instead,
  which should also remove Get Your Wish's oversized water reflections. This
  is the strongest lead from the logs, not a confirmed cause. See Added for
  what the next log will show if it still crashes.
- **Vivify Lite was the full mod under another name.** `qpm s qmod` runs the
  build again, and that second build configured CMake without `VIVIFY_LITE`,
  so the full library replaced the lite one before packing. The lite setting
  is now cached in the build directory and set on the packing step. CI also
  fails if the lite QMOD's library lacks the lite marker.
- **Settings text overlapping** ([#101](https://github.com/trail-b1az3r/vivify-quest/issues/101)).
  Every text in the Vivify tab now reserves its own height. The status line
  and the This Map row have a fixed height, wrap, and end in an ellipsis
  instead of drawing over the controls below. Setting labels shrink to fit
  beside their control. The empty rows at the bottom now reserve real height,
  so the last settings are no longer cut off by the scroll view.

### Added
- **Level start and level end are logged line by line.** For 20 seconds after
  a Vivify level starts, and after it ends, every log line is flushed to disk
  as it is written. A native crash in those windows (the Get Your Wish and
  Burning Sands crashes, the crash on the way back to the menu) no longer
  loses the last lines.
- **A Beat Saber 1.45.3_30054 build, ready for when its dependencies
  ship.** A new workflow, `Build Quest Mod (Beat Saber 1.45.3)`, builds the
  same source for 1.45.3. `scripts/use-game-target.py` with
  `targets/1.45.3.json` points `qpm.json` and `mod.json` at that game's
  libraries. Vivify needs CustomJSONData and Tracks, and neither has a 1.45.3
  release yet (Tracks, Noodle Extensions and Chroma only have unreleased
  `v1.45.3` branches). Until they do, the workflow names what is missing in
  its summary and stops without building; this is not a failure. Once they
  are released it builds full and Lite QMODs named `...-bs1.45.3.qmod`, and
  any game changes Vivify has to follow show up as compile errors.
  Code specific to 1.45.3 can test `VIVIFY_GAME_1_45_3`.
- The per-level settings line also shows `mapRealtimeShadows` and
  `mapReflectionProbes`.
- **Mirror diagnostics** for reflections that turn with the head instead of
  staying in place ([#81](https://github.com/trail-b1az3r/vivify-quest/issues/81)).
  Each visual check (5, 30 and 90 s) logs the game's active mirrors and what
  each one renders with. It also lists every enabled camera, since each camera
  that sees a mirror renders its own reflection. Lifelike's floor mirror is
  up from 73 s to 92 s, so the 90 s check catches it. Vivify does not touch the
  game's mirrors, and the comment on #81 says the same problem was in 0.14.7.
  This is for finding the cause, not a fix.

### Changed
- **Converted maps are converted again** (conversion version 21) to pick up
  the stereo fixes above.
- Realtime reflection probes are off on Vivify maps unless **Map Reflection
  Probes** is on. That also saves GPU time on every map that uses them.

## [0.15.0] - 2026-10-28

### Fixed
- **Shaders that write only depth now draw on converted maps.** A pixel
  program that writes depth (or coverage) and no colour declared that output
  as a colour output at `layout(location = 4294967295)`. No GLSL ES compiler
  accepts that, so every variant of the shader drew nothing. In
  [Through The Screen](https://beatsaver.com/maps/43a5d) that was all 18
  programs of its `AreaLit/LightMeshClear` shader. Every one of its programs
  and every one of [Yoi Okashi](https://beatsaver.com/maps/43a4b)'s now
  compiles and links under glslang, and a translator test covers the case.
- **Converted maps are converted again** (conversion version 20), so they
  pick up this fix and 0.14.27's geometry pass-through fix, which went out
  without a version bump. Crash-guard strikes start fresh too.

### Added
- **Breadcrumbs through a level's end.** "The game crashes after a Vivify
  level" came with no log. Each step of a level's teardown now writes a
  `Vivify level end:` line and flushes it to disk, as does selecting a level
  again on the way back to the menu. After a crash, the last such line in
  `vivify_global.txt` names the step it happened in. That file keeps earlier
  sessions; `VivifySession.txt` is overwritten when the game starts again.
- **The visual check summarises what is drawing.** At 5 and 30 seconds it
  logs how many renderers are active, how many have no shader this GPU can
  run, the shaders drawing the most of the scene, and how many screen effects
  are running. A mostly-unrunnable scene is listed under "Likely visual
  problems". This is for maps that are just black.

### Known, not fixed
- The crash after a Vivify level is not found yet. Nothing in 0.14.26 to
  0.14.29 that runs at a level's end showed a fault when checked offline. The
  breadcrumbs above are there to find it.
- Through The Screen and Yoi Okashi were black, and it is not known whether
  the fix above is all of it. Every shader of Yoi Okashi already compiled
  before, so its black screen has another cause. Both maps' bundles load
  cleanly and every asset they use is found. One shader in Through The
  Screen, a particle visualizer, still cannot be translated: its geometry
  stage reads the eye index.

## [0.14.29] - 2026-10-28

### Fixed
- **The mod builds again.** 0.14.27's saber-trail fallback for Custom Models
  called a function whose definition was never included, so the qmod
  compiled but failed to link. 0.14.27 and 0.14.28 never produced a build.
- **`vivify_global.txt` and `VivifyReport.txt` are written again, or say why
  not.** Of the three log files only the session log reliably appeared. The
  other two were opened in append mode, and any failure was swallowed without
  a trace. Both now open the way the session log does: created when missing,
  otherwise opened and written at the end. Each file's path, or the exact
  reason it could not be opened, is now among the first lines of the session
  log. A failure opening one file no longer stops the other two from being
  tried, and the report gets a `SESSION STARTED` line every launch.
- **Replay renders of converted maps, including BeatLeader replays played
  through the Replay mod.** Since 0.14.28, Replay Render Mode applied only
  while Replay renders, but Replay decides to render only when Render is
  pressed, after Vivify had already chosen and loaded the map's normal build.
  So a render got the build the headset draws, which the render camera does
  not. With the setting on, the single-view build is now prepared in the
  background when the map is selected. When the render starts, Vivify plays
  it instead, and logs which one it played.
- **Note bodies black on maps that bring shadow-casting lights (RSIH).**
  0.14.1 ignored a map's own shadow settings, but RSIH's prefab also adds two
  directional lights with soft shadows. Those still cast shadows whenever the
  game's quality level allows them, and under multiview the shadow map comes
  out fully dark, so notes showed only their arrows. With "Map Realtime
  Shadows" off (the default), realtime shadows are now off for the whole
  Vivify level and restored after.
  - Read from RSIH's bundle and the 0.14.1 notes; not tried on a headset.
    The new visual check (below) logs a live note's parts, so if bodies are
    still missing the log shows why.

### Added
- **Use Windows Bundle for a map** (This Map, at the top of Vivify's
  settings). The selected map is played from its converted Windows bundle
  even though it ships a Quest one. The choice is kept per song folder, takes
  effect at once, and falls back to the Quest bundle when the map has no
  Windows build. For maps like YOU, whose Quest build ships every shader but
  draws less on the headset.
- **Visual checks and a "Likely visual problems" list.** At 5, 30 and 90
  seconds into each Vivify level, Vivify records what is on screen:
  - how many live notes have a body or prefab that cannot draw;
  - a full dump of one live note's renderers (shader, supported, enabled,
    queue, and its dissolve `_Cutout` and colour);
  - the lights and shadows the scene has, and the ambient and sun settings;
  - whether the main camera draws the notes' layer.
  Each level's VivifyReport block now opens with a plain list of what is most
  likely to look wrong: shaders that are DirectX-only or refused by this GPU,
  materials on stand-in shading or with no usable shader, undecodable
  textures, the visual check's findings, and a pointer to Use Windows Bundle
  when it might help.

### Changed
- **Settings are less cluttered.** Everyday settings (This Map,
  Performance, Gameplay, PC Maps, Diagnostics) come first, and the rest sits
  behind **Show Advanced Settings**. Labels are shorter so they fit beside
  their controls, and the log files are listed on one line.

### Known, not fixed
- Expedition 33 ("[Gamified Vivify] Lumière") without its Chroma look with
  GraphicsTweaks installed. That map uses only Chroma for its environment
  and note colours, plus one Vivify prefab and no Blits, so none of Vivify's
  GraphicsTweaks-related code runs on it. A session log from that map with
  GraphicsTweaks on would show the visual check's light and camera lines.
- YOU's notes that sometimes disappear: its glass notes read the screen
  through a GrabPass. That is the first suspect, but it is not confirmed.
  The visual check counts prefab notes with nothing that can draw.

## [0.14.28] - 2026-10-27

### Fixed
- **Black Windows maps with Replay Render Mode left on (#92, likely #93).**
  The setting builds converted maps with single-screen programs only. Replay
  renderers can draw those, but the headset draws none of them, so a player
  who turned it on saw every converted map black until they turned it off
  (as the reporter of #92 found). It now applies only while the Replay mod
  is actually rendering a replay, checked through Replay's own API. Leaving
  it on no longer affects normal play, and without Replay installed it does
  nothing. The menu label says so, and the per-level settings line in the
  log now includes `replayRenderMode`. #92's log shows the cause: the
  converted caches carry the `_replay` suffix, but the settings line had no
  field for the setting.
  - Read from Replay 0.5.2's source: its render flag is set when Render is
    pressed, before the level loads, which is when Vivify picks the bundle.
    Not tried on a headset.
- **Videos follow the song speed (#91).** At Slower Song, Faster Song, a
  Practice speed or a mod such as BSNightcoreQuest, a map's videos kept
  playing at 1x. A video attached to a note or saber prefab was also yanked
  back to the song every time it drifted 0.15 s, so it stuttered. Videos
  now play at the song's speed, both those on note or saber prefabs and
  those in `InstantiatePrefab` objects, which were not tracked at all.
  - Animators and particle systems already followed the song speed, and
    property animations already run on song time; neither changed. Textures
    that animate in their shader (`_Time`) run on the game clock, as on PC,
    and still do not follow the song speed.

### Known, not fixed
- Mirror head-tilt in Lifelike (#81). The map's reflection is the game's
  own environment mirror: the map turns on its `Mirror` object and asks
  for mirror quality High. On Quest that renders only when GraphicsTweaks
  enables mirrors, which matches the report that the problem needs
  GraphicsTweaks. Vivify does not touch how the game renders mirrors.
  Whether the tilt also shows on a non-Vivify map with GraphicsTweaks
  mirrors on would tell if Vivify is involved at all.

## [0.14.27] - 2026-10-16

### Fixed
- **Geometry shaders that pass a varying straight through no longer leave
  their whole variant grey.** A geometry program that passed a semantic
  through (for example `TEXCOORD0`) would need one name as both its input
  and its output, so the converter refused it, and the variant stayed on
  DirectX: grey or missing models on the headset. The geometry output now
  takes a `gs_` name and the fragment stage's input is renamed to match when
  they link.
  - Reported in #60 (42 Flux: grey or missing models; Extra Sensory II) and
    the geometry-shader variants in 743 Aether (#64, #81).
  - Checked: a raw 743 Aether PC bundle now translates 34 of 35 shaders with
    all 180 programs compiling and linking under glslang, where 2 of its
    shaders were refused before. A new converter test links a pass-through
    geometry stage with its fragment stage.
- **Map saber trails work with Custom Models (#89).** Custom Models builds
  its sabers through Lapiz, which skips the game's saber setup, so the saber
  has no trail of its own and Vivify's trail, which followed that trail, was
  never made. Only Custom Models' trail was left. Vivify's trail now follows
  the saber itself when the game's trail is missing. When the map replaces
  the trail (not additive), Custom Models' trails are hidden for the level
  and come back afterwards.
  - Read from the Custom Models and Lapiz sources. Not tried on a headset.

### Compatibility
- **GraphicsTweaks bloom keeps a map's effects in the PC order.** On Quest
  the game's bloom (main effect) is off, so Vivify never placed it among a
  map's Blit effects. GraphicsTweaks (the "PC graphics settings" mod) can
  turn bloom on. Bloom then ran first, in the game's own pass, and every
  effect, including "before main effect" ones, was drawn over the bloomed
  image. When bloom is on, Vivify now renders it between the map's pre- and
  post-effects as on PC, and skips the game's pass so it is not drawn twice.
  Secondary cameras that ask for `mainEffect` get bloom as on PC. With bloom
  off, as in an unmodded game, nothing changes. The log notes when Vivify
  takes over rendering bloom.
  - GraphicsTweaks 0.1.13 (the 1.40.8 build) was read for other overlaps:
    MSAA (Vivify's effect textures already drop multisampling), resolution
    scale (effects follow the frame's real size each frame), and depth and
    smoke (Vivify still turns on scene depth for maps that read it). None
    needed a change. Its higher refresh rates and resolution do make heavy
    maps slower; Effect Resolution and Offscreen Culling help there.

### Known, not fixed
- Two geometry shaders in 743 Aether (Beat Saber Wireframe 3D-Noise and
  TriangleExplosion) read `SV_RenderTargetArrayIndex`, the eye index in
  single-pass stereo, as a geometry input. Those variants still stay on
  DirectX. Turning on Draw Geometry-Shader Effects draws them without the
  geometry stage. Passing the eye index through the geometry stage needs a
  headset test.
- Solid or white screen-effect maps (#67, #69, #87) are not reproduced here:
  their bundles are not in the reports' logs. The experimental Blit Fix
  setting is the current workaround.

## [0.14.26] - 2026-10-16

### Added
- **Two downloads per release.**
  - `Vivify-v<version>.qmod`: the full build, every feature.
  - `Vivify-Lite-v<version>.qmod`: the feature set of 0.14.7 (plus the
    geometry-shader setting, which the issue asked for). The lite build
    hides and switches off everything added after 0.14.7: effect resolution,
    culling, the PC-bundle-only option, crash guard toggle, prepare shaders,
    replay render mode, the blit fix, the Reset and Redownload buttons, and
    the scene-depth scan (depth stays on, as in 0.14.7). Its converter also
    translates every shader variant, as 0.14.7 did, and it keeps the
    freeze fix from 0.14.22 (integers in integer variables).
  - Both keep mod id `vivify`, so they share one settings file. Install one.

### Changed
- **Settings are grouped**: Performance, Shaders and Conversion, Features,
  Conversion actions, Diagnostics.
- **Finer slider steps**: Effect Resolution moves in 5% steps, Far Culling
  in 10 m steps.
- The bottom of the settings menu is no longer clipped: spacer lines follow
  the diagnostic paths.

### Not changed yet
- Mirror and reflection head-tilt (issue #81): reflections still move with
  the headset. This build does not fix it; it needs a headset test to be
  sure of the cause.

## [0.14.25] - 2026-10-13

Requested as "0.14.24.1"; qpm and QuestPatcher only accept three-part
versions, so it ships as 0.14.25. Every feature and setting is unchanged.

### Changed
- **Fewer frame hitches from garbage collection.** Every frame with a map
  effect running, Vivify created a new command buffer for each blit (and one
  per mid-render effect group, plus one per depth copy for map-created
  cameras), then threw it away. That steady managed garbage is what the
  garbage collector pauses the game for. The buffers are now created once
  and reused.
- An animated global shader keyword is switched only when its state
  changes, not on every frame of the animation.

### Fixed
- **Compatibility with other mods.**
  - Vivify's part of every hook it shares with the game and other mods
    (sabers, notes, bombs, chains, debris, cut effects, pause, image
    effects) is now isolated: if it throws, the error is logged once and
    the game and the other mods carry on. Until now such an error unwound
    through the other mods' hooks and usually crashed the game.
  - The game's room recentering (VRCenterAdjust) runs untouched outside
    Vivify maps. Vivify was skipping it in the menu and in ordinary maps,
    so it differed from the base game everywhere, not just in Vivify maps.
  - A failure in Vivify's start-up, or an unreadable config file, no longer
    terminates the game at launch: Vivify disables itself or starts from
    its defaults, and every other mod keeps working.
- The session log now lists every loaded mod and its version at startup,
  so a problem caused by another mod can be spotted from the log.

## [0.14.24] - 2026-10-10

### Added
- **Use Only PC Bundle For Missing Shaders** (settings, off by default).
  When a map's Quest bundle shipped shaders empty that its PC build has,
  the whole map is played from the converted PC build instead of the Quest
  bundle with those shaders patched in.
- **Crash Guard** (settings, on by default). Off, a converted map is never
  put into the grey untranslated fallback, however its loads ended.

### Fixed
- **Converted maps stuck grey with invisible notes (Yoi Okashi to Warui
  Okashi).** Two loads of a converted map that never finish put it into the
  crash guard's fallback: converted again without shader translation, so
  everything draws as a grey stand-in and replaced notes can disappear. It
  stayed that way until the converter changed. The freezes caused by other
  mods (Adaptive Audio Latency and others) counted as strikes, so maps went
  grey that have nothing wrong with them: Yoi Okashi's bundle converts with
  all 24 shaders and 163 variants linked, and all 216 programs compile and
  link under glslang.
  - Conversion cache version 19 clears every strike, so each converted map
    gets its translated shaders back once.
  - A map loaded in the fallback is now named in the session log, with how
    to get it out (Force Reconvert All, or Crash Guard off).

## [0.14.23] - 2026-10-10

### Added
- **Offscreen Culling** (settings, on by default). Animators in a map's
  prefabs and replacement notes stop updating while none of their renderers
  is on screen, and resume at the right time once one is. An animator with
  nothing to draw (one moving a light or a camera) keeps animating.
- **Far Culling Distance** (settings, 0-1000 m, off by default). Nothing
  farther than this from the player is drawn. It is off by default because
  far scenery is part of many maps' look; try 150-300 m on heavy maps.
- **`vivify_global.txt`**, a log that is never cleared: every session is
  appended, with a timestamp on each line. Past 9 MB it continues in
  `vivify_global-p2.txt`, `-p3` and so on. When all parts together pass
  1 GB, the older half of them is deleted.
- The per-level settings line in the session log now includes Effect
  Resolution, scene depth, Prepare Shaders, geometry effects and both
  culling settings.

### Notes
- A 0.14.22 log of 743 Aether runs smoothly until the map starts its
  `IntroBokeh` full-screen blur at about 2 seconds; the stalls follow it.
  That blur is GPU work that culling does not remove. **Effect Resolution
  50%** is the setting that reduces it.

## [0.14.22] - 2026-10-07

### Fixed
- **Converted maps freezing on start.** The shader translator stored
  integers (loop counters, true/false flags, indices) in float variables as
  bit patterns. As floats, the integers 1, 2, 3 are denormals, and GLSL ES
  lets the GPU flush those to zero, which Adreno does. A loop counter
  therefore never got past zero, the shader looped forever, and the game
  hung on the first frame that drew it. A 0.14.21 log of 743 Aether shows
  exactly that: the level loads, the first notes spawn, then nothing more.
  - Temp registers are now integer variables that hold the raw bits. Float
    instructions reinterpret them; integer ones use them as they are. No
    integer passes through a float anywhere: in the 194 programs of a
    converted 743 Aether, every one of its 304 loop counters now counts as an
    integer, and all 194 compile and link under glslang.
  - Conversion cache version 18: converted maps reconvert once, and a map
    the crash guard had marked gets its translated shaders back.
- **Wrong integer constants in converted shaders.** DXBC's `mov` has no
  type, so integer literals were printed as floats. -1 (DXBC's "true") is a
  NaN as a float and was written `0.0`, and 1 became `1.4e-45`. Conditions
  came out false, and loops started at the wrong value (743 Aether's voronoi
  loops ran 0..1 instead of -1..1). Typeless copies (`mov`, `movc`, `swapc`)
  now move bits.
- The stereo eye index and other integer built-ins (`SV_InstanceID`,
  `SV_RenderTargetArrayIndex`, ...) are integer variables too, so eye 1 can
  no longer be flushed to eye 0.

## [0.14.21] - 2026-10-07

### Changed
- **Less lag: scene depth only for maps that read it.** Every Vivify map had
  the main camera render a depth texture, a second pass over the whole
  scene every frame. Vivify now checks the map's shaders in the background
  when it loads the bundle, and skips that pass when none of them samples
  `_CameraDepthTexture`.
  - Of the bundles checked, Hold My Hand (its Quest build and its converted
    PC build), Dialtone, HALO CE, geekd and Yoi Okashi read no depth. 743
    Aether (3 shaders) and Burning Sands (2) do, and keep it.
  - A map that asks for depth itself (`SetCameraProperty`) still gets it.
    Until the check has finished, depth stays on, as before.
  - In a 0.14.20 logcat of 42 Flux, the GPU ran at 96-97% at its top clock
    and the game dropped to 53-80 FPS once the map's effects started.

### Added
- **Frame stalls in the session log.** A gameplay frame that takes half a
  second or more is now logged with the song time and the bundle, up to 10
  per song. A 0.14.7 log of a converted 743 Aether showed the game not
  drawing for about 86 seconds at song start, with nothing in the log to
  mark it. The next log of a freeze will show how long it lasts and where.

## [0.14.20] - 2026-10-01

### Added
- **Effect Resolution % (lower = less lag)** setting, 25-100%, default 100.
  It renders a map's post-process effects (blits on the screen and the
  screen textures maps create) at that share of the eye resolution and
  scales the result up. Full-screen raymarchers and distortion effects cost
  per pixel, so 50% does a quarter of the work. At 100% nothing changes.
  Cameras a map creates still render at full resolution.

## [0.14.19] - 2026-09-30

### Added
- **Redownload All Vivify Maps** (settings, press twice). It lists every
  installed Vivify map in
  `/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/VivifyMaps.txt`
  (BeatSaver key, song hash, folder, song name). It then deletes the
  converted bundle cache and replaces each map's folder with a fresh
  download from BeatSaver: the exact installed version when BeatSaver still
  has it, otherwise the map's current version. Use it when maps stay broken
  even on an older release: it returns every Vivify map to what its mapper
  uploaded.
  - A map's old folder is deleted only after its new copy has downloaded and
    unpacked, so a failed download never loses a map. The list file records
    the result for each map.
  - Songs refresh when it finishes.

### Fixed
- **Broken bundles left in song folders.** A PC bundle Vivify downloaded
  into a song folder was written straight to its final name. A download cut
  short by closing the game during a freeze, or an error page served as a
  success, stayed behind as the map's bundle, and every version, older ones
  included, kept loading it. Downloads now go through a `.part` file and are
  kept only if they are an asset bundle.

## [0.14.18] - 2026-09-30

### Fixed
- **Converted maps freezing.** A PC bundle carries shader variants a Quest
  can never use: GPU-instanced copies (Vivify turns instancing off on
  converted materials) and, in Unity 2019 maps, an extra stereo copy. The
  converter translated all of them, leaving that much more for the game to
  load and the GPU to compile.
  - In 743Aether, 573 of 774 shader program references were unusable.
  - Those are now left out of the conversion: 743Aether goes from 336
    linked variants to 90, and from 156 distinct programs to 86. Every
    shader keeps its usable variants, and all 86 programs compile under
    glslang.
  - Unity 2021 maps with the stereo split (Dialtone) are unchanged.
  - Conversion cache version 17: converted maps reconvert once, smaller.

### Changed
- **Prepare Shaders Before Playing** is now off for everyone. Its saved
  setting was reset (new config key), because it may itself have been what
  froze converted maps in the menu.

## [0.14.17] - 2026-09-30

### Added
- **Draw Geometry-Shader Effects (experimental)** setting, off by default.
  - Shaders with a geometry stage, such as wireframe notes, exploding
    triangles and similar effects in 743Aether, Through The Screen and other
    PC-only maps, are drawn without that stage instead of as grey stand-ins.
    The object-to-clip transform is added where the geometry stage did the
    projection.
  - This is the 0.14.10 fallback, off since 0.14.13. It's a setting now so it
    can be tried per player.
  - Turning it on or off reconverts affected maps when next selected, and
    first song starts may take longer while the extra shaders compile.
  - Aimed at issues #70, #60 and #64. Not verified on a headset.

### Notes on open issues
- #67 and #69 (blits turning a map one solid colour, or white until paused):
  try **Blit Fix For Screen Textures (experimental)**.
- #64 (743Aether freezing): 0.14.15 compiles shaders in the menu, and a
  single freeze no longer turns a map grey. **Reset Vivify (clean slate)**
  (0.14.16) clears maps that are already stuck grey.

## [0.14.16] - 2026-09-30

### Added
- **Reset Vivify (clean slate)** button in Mod Settings → Vivify. Press it
  twice within 5 seconds. It does, in one go, what otherwise needs a file
  manager:
  - deletes the whole `Mods/Vivify/ConvertedBundles` folder: every converted
    map, merged and donor bundle, and crash-guard note, so maps the guard
    turned grey are translated again;
  - deletes the PC bundles Vivify downloaded into **Quest** maps' song
    folders (such as Hold My Hand's `bundleWindows2021.vivify`). Vivify
    downloads them again when needed. A PC-only map's own bundle is never
    touched.
  - resets every Vivify setting to its default.

  It unloads whatever Vivify has loaded first, and it won't run while
  Convert All is going. Each map converts again the next time you select
  it. Reopen the menu to see the reset toggles.

## [0.14.15] - 2026-09-30

### Added
- **Prepare Shaders Before Playing** (setting, on by default). A 0.14.7 log
  shows the game stalled for about 88 seconds at the start of a converted
  map's song, while the headset's GPU driver compiled its translated shaders
  for the first time.
  - That compiling now happens in the menu instead, right after you select a
    converted map. Each of its materials is used once, two per frame, for
    both the single-screen and the two-eye variant.
  - The play button shows "Preparing shaders N/M..." until it's done.
  - The log says how long it took.

### Changed
- **Crash guard needs two failed loads in a row.** The first time a
  converted map's load never finishes, the translated shaders get one more
  try. Only a second failure in a row reconverts the map without
  translation (grey stand-ins). Before, one crash, or closing the game during
  a long first compile, turned a map grey until Force Reconvert. A load that
  finishes clears the first strike.

## [0.14.14] - 2026-09-30

### Fixed
- **The merge of PC shaders into Quest bundles is back, fixed.** It fills
  shaders a Quest bundle shipped empty, such as Hold My Hand's kaleidoscope.
  - Why the 0.14.8 merge drew nothing: it merged the PC bundle's normal
    conversion, which splits 2021 shaders. The merged shader's plain
    variants were then single-screen programs, and the headset's two-eye
    pass draws nothing with those.
  - The load-time stand-in that worked in 0.14.7 had used an unsplit build.
    Merges and the stand-in now both use their own unsplit conversion of the
    PC bundle, cached as `…_donor.vivify`.
  - The converter now refuses a split build as a merge donor, and a new test
    checks every merged vertex variant is a two-eye program.
  - A merge still needs the PC and Quest bundles to come from the same Unity
    version. Otherwise the shader is stood in at load, as in 0.14.7, and the
    log says which one happened.

## [0.14.13] - 2026-09-30

### Changed
- **Converted maps are built the way 0.14.7 built them.** You found that
  version looked best, and 0.14.8–0.14.12 looked worse and froze longer at
  song start.
  - The stereo split is back for Unity 2021 bundles, when the game uses
    `STEREO_MULTIVIEW_ON`. My 0.14.9 claim that it never worked was wrong.
    Unity 2019 bundles are still not split.
  - The geometry-stage fallback (0.14.10) is off. Its extra programs are
    compiled when a song starts. The converter keeps it as an option,
    unused by the mod.
  - The shader depth mapping (0.14.12) is reverted.
  - Hold My Hand: the kaleidoscope is swapped in at load, as in 0.14.7. The
    merge into the Quest bundle is switched off; it drew nothing in 0.14.8.
  - Conversion cache version 16. Converted maps reconvert once, when you
    next select them.
- Kept from 0.14.8–0.14.12, since none of them change how a map is drawn:
  - Replay Render Mode (off by default);
  - the blit fix (off by default);
  - the background-pass throttling;
  - one conversion per file at a time.

## [0.14.12] - 2026-09-29

### Fixed
- **Every map stuttering after an update or a Force Reconvert All.** The
  background pass reconverted every converted map one after another, at full
  speed, even while a song played. Your 0.14.11 log shows it redoing all 58.
  - It now runs at low priority and waits between maps while a song is
    playing.
- **Two conversions of the same map at once.** If you selected a map while
  the background pass was converting it, both wrote the same file, which
  could leave a corrupt bundle. The second conversion now waits for the
  first and uses its result.
- **Raymarchers that write their own depth drew over everything on
  converted maps.** Their depth was written in OpenGL's −1..1 clip range
  where a 0..1 depth is expected, so anything nearer than halfway sat in
  front of the whole scene. It is now mapped. (Hold My Hand's kaleidoscope
  doesn't write depth, so this does not change it.)

### Changed
- Conversion cache version 15. Converted maps reconvert once, in the
  background and throttled.

## [0.14.11] - 2026-09-29

### Fixed
- **Converted maps freezing the game (0.14.10).** The blit companion, the
  single-screen build of a map's shaders, was loaded on the main thread in
  one call. That call loaded every material in it, and with them their
  textures, whose data files the companion renames away. It now loads
  asynchronously, a step per frame, and never blocks.

### Changed
- The blit companion is now opt-in. The new setting **Blit Fix For Screen
  Textures (experimental)** is off by default. With it off, converted maps
  load exactly as they did in 0.14.9 plus the geometry-stage fallback.

## [0.14.10] - 2026-09-29

### Fixed
- **Grey stand-ins and missing models on full Windows-bundle maps.** Shaders
  with a geometry stage (743Aether's Wireframe Note, Triangle Explosion and
  the like) were left untranslated. On the headset that meant a grey stand-in,
  or nothing where only some variants failed.
  - Multiview forbids a geometry stage, so these variants are now linked
    without it. Where the geometry stage did the projection, the
    object-to-clip transform is added to the vertex program.
  - Effects built on the geometry stage (exploding triangles, wireframes) come
    out as the plain mesh with the material's own shading, in its real
    colours.
  - Checked on 743Aether: all 35 of its shaders translate, up from 34, and
    none of its variants are left on DirectX, down from 102. All 173
    distinct programs compile and link under glslang, and every one writes a
    position.
- **Blit effects missing on converted maps.** A blit into a screen texture
  or a temporary texture draws single-screen, where the two-eye programs of
  a converted map's shaders draw nothing.
  - Maps that use blits now also get a single-screen build of their
    shaders, converted in the background and cached next to the main one.
  - Any blit into a single texture uses a copy of its material on that
    build, kept in step with the original every frame. Blits into the eye
    texture keep the two-eye program.

### Changed
- **Broken Quest shaders are always replaced by their PC build.** The
  **PC Shaders For Broken Quest Shaders** setting is gone, and Convert PC
  Bundles On Device no longer stops it; only turning shader translation off
  does. Hold My Hand's merge now uses the unsplit 2021 PC build (see 0.14.9).
- Conversion cache version 14: converted maps reconvert once.

## [0.14.9] - 2026-09-28

### Fixed
- **Converted maps broken by 0.14.8, and Hold My Hand's kaleidoscope drawing
  nothing again.** Both had the same cause: the headset never picks a shader
  variant whose stereo keyword was renamed to `STEREO_MULTIVIEW_ON`. That
  held for all three places the rename was tried:
  - the 2021 keyword table (0.14.0 onward);
  - the 2019 programs (0.14.0–0.14.4);
  - the 2019 pass table (0.14.8).

  A split shader showed the headset only its single-screen program, which
  draws nothing in two-eye rendering. The kaleidoscope worked in 0.14.7
  because it came from the 2019 PC bundle, which wasn't split. In 0.14.8 it
  came from the split 2021 one.
  - Every converted map, 2019 and 2021, now gets the two-eye program in its
    plain variants. That layout has worked on the headset since 0.13.3.
  - Conversion cache version 13: maps (and Hold My Hand's merged bundle)
    reconvert once.

### Added
- **Replay Render Mode (converted maps)** setting (off by default). It
  replaces 0.14.8's Recordable 2019 Converted Maps. Turn it on while
  rendering replays or recordings, and off to play.
  - Converted maps are then built with single-screen programs only, which
    replay and recording renderers can draw. The headset draws none of them.
  - Each mode has its own cache, so switching converts each map at most once
    per mode.

### Removed
- The **Recordable 2019 Converted Maps** setting.

### Known issues
- With no single-screen programs in play mode, offscreen blits and render
  textures on converted maps can flicker again, as before 0.14.0.

## [0.14.8] - 2026-09-27

### Fixed
- **Converted Unity 2019 maps missing 3D assets, or showing grey stand-ins,
  in replay and recording renderers.** Those renderers draw through a
  single-screen camera. Since 0.14.5, a 2019 map's converted shaders only
  had two-eye (multiview) programs, which a single-screen camera can't run.
  - 2019 shaders now get separate single-screen and two-eye programs, as
    2021 ones already did.
  - What makes this work: a 2019 bundle picks its keyword variants through
    each pass's `m_NameIndices`. The stereo keyword `STEREO_INSTANCING_ON` is
    now renamed to `STEREO_MULTIVIEW_ON` there, in place. 0.14.0–0.14.4
    renamed it inside the programs, which Unity doesn't read.
  - Checked on 743Aether's real 2019 bundle:
    - 40 of its 41 keyword entries renamed (the 41st is in the one shader
      that can't be translated);
    - 387 stereo variants split;
    - all 313 distinct programs compile and link under glslang (157
      single-screen, 156 two-eye).

### Added
- **Recordable 2019 Converted Maps** setting (on by default). If converted
  2019 maps lose their notes or visuals in the headset, turn it off: that
  would mean the headset doesn't pick up the renamed keyword.

### Changed
- The cache marker records this setting, so every converted map reconverts
  once, and again whenever the setting changes.

## [0.14.7] - 2026-09-27

### Fixed
- **Hold My Hand's kaleidoscope still not drawn.** Two causes, both seen in
  the 0.14.6 log:
  - **The load-time swap never happened.** It only replaced shaders that
    Unity reported as unsupported. A shader shipped with no programs reports
    itself as supported and draws nothing, so no material was ever changed.
    The swap now goes by the shader's name, and the log names each material
    it changes.
  - **The merge was refused.** The song folder only had the Unity 2019 PC
    bundle, while the Quest bundle is Unity 2021, and a shader can only be
    merged between bundles of the same version. The mod now picks the PC
    build that matches the Quest bundle's Unity version, and downloads it by
    its `Info.dat` checksum when the song folder doesn't have it. A PC bundle
    of the other version still stands in at load if that download fails.

## [0.14.6] - 2026-09-27

### Added
- **Broken Quest shaders are merged into the Quest bundle itself.** Hold My
  Hand's Quest bundle ships its raymarched kaleidoscope with no programs,
  because the mapper's Unity failed to compile it for Android.
  - When a Quest bundle has shaders like that, the mod downloads the map's PC
    bundle if the song folder doesn't have one, and converts it.
  - It then writes a copy of the Quest bundle with the PC build of each
    empty shader put in its place. Every material that uses the shader loads
    with a working one, with no swapping at run time.
  - The copy is cached in `Mods/Vivify/ConvertedBundles/` and loaded on every
    later play. The song folder's own bundle is not changed.
  - The Quest shader keeps its own references (default textures, fallback)
    when the PC build has the same number of them; otherwise they are
    cleared, and the log says so.
  - A shader is only moved between bundles built by the same Unity version.
    If the merge can't be done, the 0.14.5 run-time stand-in is used.
  - If the merged bundle crashes the game, the next selection loads the Quest
    bundle as it shipped.
- `conv --merge` in the host tool, with tests. The merge was also checked on
  Hold My Hand's real Quest bundle: the other 25 shaders read back unchanged.

## [0.14.5] - 2026-09-27

### Fixed
- **Notes and most visuals invisible on converted maps built with Unity 2019.**
  This was a regression in 0.14.0–0.14.4. It affected most maps whose PC
  bundle was downloaded or converted, such as Yoi Okashi to Warui Okashi and
  Through The Screen.
  - What went wrong: the stereo split from 0.14.0 renamed the stereo keyword
    inside each program, but Unity picks a 2019 shader's variants through the
    pass's `m_NameIndices`, which the rename never reached. The eye cameras
    drew the single-view programs, which draw nothing in the headset's
    two-eye (multiview) pass.
  - The fix: 2019 bundles now convert the way they did in 0.13.3. Only 2021
    bundles, whose keyword table is patched where Unity reads it, get
    separate single-view and multiview programs.
  - A new test fails without the fix.
- **Hold My Hand's kaleidoscope: the PC build of its shader is now found.**
  The step added in 0.14.2 asked the PC bundle only for Shader assets. A map's
  shader is almost always pulled in by the material that uses it, so it found
  nothing ("0 found in the PC bundle"). It now collects shaders from every
  material and prefab in the bundle. If a shader is still missing, the log
  lists the ones the bundle does contain.

### Changed
- Conversion cache version 12, so maps converted by 0.14.0–0.14.4 reconvert
  by themselves.
- The README is shorter. Its per-version history moved to this file, and the
  credits are fuller.

## [0.14.4] - 2026-09-27

### Added
- Vivify maps with no Quest assets now download their PC bundle, using the
  `windows2021`/`windows2019` checksum in `Info.dat`, and convert it. The same
  fallback runs when a Quest bundle download fails or times out.

### Changed
- Every bundle download is logged, including the resolved URL, the bytes
  written, and the HTTP/curl status on failure.
- The PC-shader download for broken Quest shaders gives up after three
  minutes instead of holding the play button.

## [0.14.3] - 2026-09-27

### Fixed
- Custom notes grey on Burning Sands. Small named cbuffers, such as the
  instancing `Props` buffer that holds `_Color`, are loose uniforms again.
  Only cbuffers over 2 KB become uniform blocks, each with an explicit
  `layout(binding = N)`.
- The PC-shader step mistook the map's own `bundleAndroid2021.vivify` for its
  PC bundle. It now only takes `bundleWindows2021.vivify` or
  `bundleWindows2019.vivify`, and otherwise downloads one.

### Known issues
- 743Aether's wireframe note shader uses a geometry stage, which multiview
  rendering forbids. Its stand-in does not take the note colour yet.

## [0.14.2] - 2026-09-27

### Added
- A PC-build stand-in for shaders that a Quest bundle ships empty. Hold My
  Hand's raymarched AudioLink kaleidoscope failed to compile for Android when
  the map was built. The mod now converts the map's PC bundle and uses the
  PC build of that shader instead. New setting: **PC Shaders For Broken
  Quest Shaders** (on by default).

### Changed
- Shader names are read from `m_ParsedForm.m_Name`, so logs and scans name
  every shader.

## [0.14.1] - 2026-09-27

### Changed
- Map realtime shadows from `SetRenderingSettings` are now opt-in (new
  setting **Map Realtime Shadows**, off by default). With shadows on, the
  shadow map comes out fully shadowed under multiview, which is the suspected
  cause of RSIH's missing note bodies.

## [0.14.0] - 2026-09-27

### Added
- **AudioLink for Beat Saber 1.40.8 on Quest**, with an **AudioLink** setting
  (on by default). It is a port of Aeroluna's BSAudioLink, following
  RedBrumbler's BSAudioLink-Quest where the Quest differs. It uses the
  AudioLink 3.1.2 analysis shader, run through this mod's own converter.
  - It feeds in the song's audio, timing, media state and theme colours.
  - It publishes `_AudioTexture` globally.
  - It registers the SongCore `AudioLink` capability.

### Fixed
- Flicker and garbage on converted maps. Converted shaders get separate
  single-view and multiview programs (the multiview ones under
  `STEREO_MULTIVIEW_ON`), so blits, render textures and secondary cameras
  draw again. This only happens when the game actually uses
  `STEREO_MULTIVIEW_ON`.

## [0.13.3] - 2026-09-27

### Fixed
- Everything a translated shader drew landed in the wrong place. The per-eye
  camera matrices are now read from Unity's `UnityStereoGlobals` uniform
  block, instead of loose uniforms that Unity never updates.

## [0.13.2] - 2026-09-27

### Changed
- GPU instancing is turned off on materials from converted bundles, so each
  note in a chord or chain is drawn with its own transform.

## [0.13.1] - 2026-09-27

### Fixed
- Per-instance arrays in translated shaders are sized at load time
  (`UNITY_RUNTIME_INSTANCING_ARRAY_SIZE`) instead of Unity's placeholder of 2.

## [0.13.0] - 2026-09-26

### Added
- A crash guard. A converted bundle that took the game down is reconverted
  without shader translation the next time its level is selected.

### Fixed
- Crash on selecting a converted Unity 2019 level. Translated programs now
  keep the 4-byte alignment Unity expects before the data that follows the
  code.
- Dialtone translated 0 of 3 shaders; now 3 of 3. The inline layout of
  parameter blobs (Unity 2021.3.10+) is now read.

## [0.12.0] - 2026-09-26

### Added
- **Scene depth for map shaders** setting (on by default). The camera renders
  `_CameraDepthTexture` for raymarchers and distortion effects.

### Fixed
- The converter translates real PC shaders. Unity strips DXBC reflection from
  built bundles, so reflection is now rebuilt from `m_ParsedForm` and the
  parameter blobs. On 743Aether, 34 of 35 shaders translate, up from 0.
- GPU-instanced variants, 2019 double-wide stereo variants, `float3` arrays
  in constant buffers, and shaders with subroutines now translate.
- The note colour aliases (`_BaseColor`, `_TintColor`, `_MainColor`) are only
  written to stand-in shaders, never to a map's own shader.
- `VRCenterAdjust.Update skipped` was logged every frame.

## [0.11.0] - 2026-09-26

### Fixed
- Converted shaders now actually run on the Quest:
  - variants in `m_ParsedForm` are relabelled as GLES;
  - stages are linked into one GLSL program;
  - programs are emitted for multiview, with each eye's projection taken
    from the single-pass-instanced twin.
- The program store is read with Unity's real layout: one entry table, with
  segments and parameter entries.

## [0.10.0] - 2026-09-24

### Added
- Features merged from other Quest forks:
  - Blit material and order aliases, clearing Blits, and persistent Blits
    (`"duration": -1`);
  - named enum values in `SetRenderingSettings`;
  - the rest of `RenderTextureFormat`.

### Fixed
- Notes drawn pure white.
- Levels coming out white or black:
  - HDR colours were clamped to white;
  - black emission was taken as the colour;
  - rim and outline colours tinted whole meshes;
  - textures that cannot be sampled were used anyway.

## [0.9.14]

### Fixed
- The CPU texture decoder is given readable pixels. Block-compressed textures
  in converted bundles are marked readable, with their pixels kept in the
  companion stream.

## [0.9.13]

### Fixed
- Every converted level went black. The stand-in shading carried the wrong
  colour and texture properties.

## [0.9.1]

### Changed
- Both diagnostic files are `.txt`, in one folder. The session log is
  buffered and capped at 8 MB.

## [0.9.0]

### Added
- A per-level report file, with one block when the level starts and one when
  it ends.
- **Force Reconvert All (ignore cache)** in settings.

## [0.8.9]

### Added
- A watchdog: Vivify stands down instead of hanging the game when per-frame
  work runs long. Level-load phases are timed.

### Fixed
- Fallback-shader search results were not cached.
- Texture decoding was unbounded on the main thread.

## [0.8.8]

### Fixed
- The mod would not load at all.

## [0.5.0]

### Added
- An on-device PC → Quest bundle converter, and **Convert All PC Bundles
  Now**.

### Fixed
- Custom sabers did nothing.
- Notes going invisible partway through a song.
- Arcs and other transparent geometry disappearing.
- Converted bundles rendering nothing: broken shaders now fall back to a
  stand-in, and textures are decoded on the CPU.
- Raymarching and depth-driven effects:
  - the depth texture format;
  - depth-only cameras;
  - `targetTexture` breaking stereo.

