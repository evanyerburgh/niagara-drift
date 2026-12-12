---
title: Scenes and banks
intro: "The white keys: your sounds, coming in slowly or crossfaded in by pressure"
---

<!-- SPDX-License-Identifier: GPL-3.0-only -->

## Scenes and banks

The white keys play your saved sounds, coming in slowly, or crossfading as you press.

## Scenes

<img src="../../img/keys-scenes.png" width="720" alt="The white keys 1 to 8 picked out: each holds a scene. Tap: move to it; press: crossfade toward it; SAVE + tap: store the sound there">

White keys 1–8 hold scenes: saved sounds you move between.

> **What a scene keeps.** The sound and its Tuning, but not the room: Pressure, Stereo, Tune, Pitch lock, the Setup
> times and the MIDI page (Notes, Channel, Split at, Sync) stay as they are.

### Tap a new scene key

Moves to the scene, and stays. The change leaves slowly, moves fastest halfway and settles in.

### Press a new scene key

Crossfades toward the scene, as far as you press. Let go and it moves back.

### Keep a blend

Tap [[SEL]] while pressing: the blend stays.

### Take it

Press all the way and hold a moment: the scene stays when you let go.

### Undo

[[SEL]] + [[SAVE]]: back to the sound before. Again: forward.

## Scene banks

Eight banks of eight scenes: banks 1 and 2 hold the presets, and banks 3 to 8 are yours. The screen names a sound by
bank and key: 3.5 for bank 3, key 5, and 1.2 for Niagara.

### Save a scene

Hold [[SAVE]], tap a key.

> **SAVE first.** Hold SAVE before you touch the key: a key pressed first plays its scene instead. The presets can't
> be saved over.

### Pick a bank

<img src="../../img/keys-banks.png" width="720" alt="The eight scene keys picked out, each with the bank it picks while SEL is held: the presets 1 and 2, then banks 3 to 8">

Hold [[SEL]] and tap a scene key: the bank of that number, counted from the left. Its scenes are then on white keys
1–8.

| Key | Bank |
|---|---|
| [[F3]] | 1, presets |
| [[G3]] | 2, presets |
| [[A3]] | 3 |
| [[B3]] | 4 |
| [[C4]] | 5 |
| [[D4]] | 6 |
| [[E4]] | 7 |
| [[F4]] | 8 |

### The map {#map}

Hold [[SEL]] a moment and the screen shows the bank you're on, its scenes beside the gestures:

- **Bank and scenes**, one row for each scene key: the bank's number in a white box on its key, each saved scene's
  name, the one playing in a gold bar. Tap another scene key while SEL is held and the map shows that bank.
- **Gestures**, one row for each gesture key, top to bottom from [[G4]] to [[G5]].
- **The battery** at the top right: three bars, red at one or none; gray while a computer or phone is connected over USB (its power then).

The map waits a quarter of a second, so a quick SEL move doesn't show it, and a second and a half on a page where SEL
also changes a knob's job.

## Good to know

### Playing scenes

- **The change** takes the Scene time (Setup 1). Turn a knob to stop it part way. A press follows your finger instead,
  at its own speed.
- **The switches** (a black key's setting, a type, the Tuning) change one after another through the middle of the
  change, not all at once, each fading over a third of the change (or the Morph, if that's longer). An engine or a
  noise source crossfades from half way.
- **A tap** is anything let go within half a second, however hard.
- **The scene you're on**, nothing changed, only flashes its key when tapped: nothing moves, and Undo keeps the sound
  before it.
- **The screen** says how far a press has gone ("3.5 40%"), "KEPT" for a kept blend, and "→ 3.5" as it moves back.
- **The keys' lights:** lit keys hold a scene; the one you're on blinks slowly until you change something.
- **Keys 9–16** are the [gestures](gestures.md).

### From 0.4

- **Your banks are numbered 3 to 8** since 0.5: 0.4's bank 1 is bank 3, its 6 is 8, and SEL picks them with the scene
  keys instead of the gesture keys. Your scenes are where they were, and 0.4 still reads them.
- **The presets moved:** Bare is 1.1 (P16 before), Niagara 1.2 (P1), Embers 2.8 (P2); the rest kept their keys.

### From 0.2

- Scenes on keys 9–12 moved to empty keys 1–8, their own bank's first, then banks 6 and 7 if needed (the screen says how many); none is written over. 0.2's presets that 0.3
  doesn't keep (Eerie, Glass, Tanpura, Whistle, Cathedral, Metal) are in bank 8, keys 1–6 (8.1 to 8.6); Heaven is now Sibyl, Clean
  is Bare. Feedback moved to KNOB 1 on Life, Cross-mod to KNOB 4 on Mods, Tune to KNOB 2 on Setup 2; HOME opens
  Drones, FX opens Space.
