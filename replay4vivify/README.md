# Replay4Vivify [Discord](https://discord.gg/BzjvddRcbn)

Watch back your best scores with vivify support!

## FAQ (Frequently Asked Questions)
- Does the mod come with Vivify?
  - No the mod does not come with vivify, you have to get a port of it I recommend this port [Vivify-Quest](https://github.com/trail-b1az3r/vivify-quest)



- How do I record a replay?
  - Just play. The mod records every play itself, as a `.bsrp` file in `ModData/com.beatgames.beatsaber/Mods/Replay4Vivify/replays`, and adds a replay button next to the play button. You can turn this off with "Record Replays" in the mod's settings.
  - Clears are kept. Of failed, quit and practice plays, the newest ten of each map and difficulty are.
  - Replays by Vivify, [BeatLeader](https://github.com/BeatLeader/beatleader-qmod/releases) and [ScoreSaber](https://scoresaber.com/quest) are shown too. A play that Vivify or BeatLeader recorded as well is listed once.
  - Replays from the old 1.17.1 replay mod are available to view, but cannot be recorded. Recording them will never be added because their format is much worse for viewing and rendering.

- What is a `.bsrp` file?
  - [HighSaber](https://highsaber.ing)'s replay format: a BeatLeader recording together with the colors you played with, your ReeSabers preset and what your sabers did while a trick mod moved them. The format is described [here](https://github.com/trail-b1az3r/high-saber/blob/main/docs/BSRP.md).

- Which encoder should I pick for videos?
  - H264 plays everywhere. HEVC looks better at the same size. Both use the headset's video chip and are fast.
  - AV1 and VP9 are encoded in software, by the processor. Renders take longer, but browsers play the files, and AV1 has the best quality for its size. Since 0.6.1, AV1 uses SVT-AV1, which is much faster than VP9 and than 0.6.0's AV1. Lower the resolution if a render takes too long.
  - The log says during a render how many frames a second are made, and how often the game waited for the encoder. When it hardly waits, the game itself is the slower part, and a lower resolution, fewer mirrors or no bloom help more than another encoder.

- What is the purpose of the Render Video feature?
  - The Render Video feature allows Quest gameplay to look identical to (or even better than) PC recordings. You can set FOV, enable mirrors, bloom, etc all running smoothly at the resolution and framerate you want.

- How can I know how close my render is to finishing?
  - During a render, information about the level and the rendering progress will be displayed on the screen of the Quest, including a timer showing how much of the level has been rendered so far, and the total length of the level.

- How can I exit a render before the level ends?
  - Enable "Allow Pauses" in the rendering section of the mod settings before starting the render and exit through the pause menu.
  - If you started the render without that setting enabled, you can exit the game through the Quest menu, but the output will not be saved.

# Credits

[Metalit](https://github.com/Metalit) for making the actual replay mod

[NSGolova](https://github.com/NSGolova) for making the BeatLeader format and recorder, buggy as it may be

[Fern](https://github.com/Fernthedev) for the original version of Hollywood, the renderer

[GRFN](https://github.com/donoigabriel6-a11y) me, for adding the vivify support

[Sc2ad](https://github.com/Sc2ad) and the rest of the Quest modding people
=======
Replay Mod made to work with trail-b1az3r vivify!
>>>>>>> 71fcda085a03203a2077832e6836e669d75f2176
