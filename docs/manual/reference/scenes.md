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

[[SEL]] + [[SAVE]]: back to the sound before, and the screen says UNDONE. Again: forward, REDONE.

## Scene banks

Eight banks of eight scenes: banks 1 and 2 hold the presets, and banks 3 to 8 are yours. The screen names a sound by
bank and key: 3.5 for bank 3, key 5, and 1.2 for Niagara.

### Save a scene

Tap [[SAVE]]: the save map shows the bank you're on, a row for each scene key. Then tap a scene key:

- **An empty key** saves the sound there at once ("SAVED TO 3.5").
- **A key with a scene** asks first ("REPLACE 3.5?"): [[SEL]] replaces it, [[F#5]] cancels, or tap another key. The
  scene keeps its name.

To save in another bank, hold [[SEL]] and tap its key while the map is up. [[SAVE]] again, a page, a knob, or 5
seconds untouched closes the map without saving ("NOT SAVED"). The presets can't be saved over.

> **In one move.** Hold [[SAVE]] and tap a key: the sound is saved there, with the same question over a scene. Hold
> SAVE before you touch the key: a key pressed first plays its scene instead.

### Name a scene {#name-a-scene}

<img class="shot" src="../media/r-naming-0.png" width="240" alt="Naming 3.1: NAME 3.1, SEL done, F#5 cancel, D#5 erase letter, SEL plus D#5 clear, KNOB 1 letter, KNOB 2 cursor, and DUSK in the scene's box with the cursor under its K">

A new scene is named by its number ("3.5"). To give it a name, tap [[G#4]] right after saving it ("[G#4] name it"), or
tap [[SAVE]], then [[G#4]], then one of your scenes. Names are up to 10 letters, shown in the header and the map.

| Control | What it does |
|---|---|
| KNOB 1 | The letter under the cursor: a space, A to Z, 0 to 9, then - . ' & # + |
| KNOB 2 | Moves the cursor; one place past the end adds a letter |
| [[D#5]] | Erases the letter under the cursor |
| [[SEL]] + [[D#5]] | Clears the name |
| [[SEL]] + [[SAVE]] | Undo: back to the name as it was; again, redo |
| [[SEL]] or [[SAVE]] | Done: the name is saved ("NAMED DUSK") |
| [[F#5]] | Cancel: the name stays as it was |

A name cleared and saved gives the scene its number again ("CLEARED 3.5"). Naming changes nothing in the sound.

### Copy a scene

In the save map, tap [[A#4]], then the scene to copy (any bank, the presets too), then where it goes: an empty key, or
a scene's after [[SEL]] says yes. The copy is exact (Pitch lock doesn't apply) and keeps its name with the next free
number: a copy of DUSK is DUSK2, of NIAGARA NIAGARA2, of TAPE 9 TAPE 10. A scene with no name is copied as "FROM 3.1".
The sound playing doesn't change.

### Move a scene {#move-a-scene}

In the save map, tap [[C#5]], then one of your scenes, then where it goes:

- **An empty key:** the scene moves there with its name, and its old key is empty ("MOVED TO 3.8").
- **A key with a scene** asks first ("SWAP 3.2 AND 3.3?"): [[SEL]] swaps the two.

Nothing is lost either way. The presets can't be moved. If the scene you're on moves, the header follows it.

### Delete a scene

In the save map, tap [[D#5]] (del), then the scene: it asks ("DELETE 3.5?"), and [[SEL]] deletes it. The presets can't be
deleted.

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
  name. The scene you're on is filled in gold, and outlined in gold once you've changed the sound. In a kept blend, or
  on the way to a scene, both are outlined, each with a white line as long as its share of the sound. Tap another scene
  key while SEL is held and the map shows that bank.
- **Gestures**, one row for each gesture key, top to bottom from [[G4]] to [[G5]].
- **The battery** at the top right: three bars, red at one or none; gray while a computer or phone is connected over USB (its power then).

The map waits a second, so a quick SEL move doesn't show it, and a second and a half on a page where SEL also
changes a knob's job. It shows only for SEL held alone: SEL + [[SAVE]] (undo) never brings it up. The save map marks
the scenes the same way.

## Good to know

### Playing scenes

- **The change** takes the Scene time (Setup 1). Turn a knob to stop it part way (Setup 1's knobs don't stop it). A
  press follows your finger instead, at its own speed.
- **The switches** (a black key's setting, a type, the Tuning) change one after another through the middle of the
  change, not all at once, each fading over a third of the change (or the Morph, if that's longer). An engine or a
  noise source crossfades from half way.
- **A tap** is anything let go within half a second, however hard.
- **The scene you're on**, nothing changed, only flashes its key when tapped: nothing moves, and Undo keeps the sound
  before it.
- **The screen** says how far a press has gone ("3.5 40%"), "KEPT" for a kept blend, and "→ 3.5" as it moves back.
  Once you change the sound, the header adds an asterisk ("1.2 NIAGARA*").
- **The keys' lights:** the scene you're on is lit, dim once you change something, the others dark. While the sound
  moves between scenes, each key's light follows its share of the sound. In the save map, keys with a scene are lit
  and empty ones dark.
- **Keys 9–16** are the [gestures](gestures.md).

### Naming {#naming}

- **[[G#4]] name it** shows after a save, copy, move or swap from the tapped save map, for 3 seconds; not after the
  one-move save (SAVE held), and not on the presets' banks. Tapped in the map, [[G#4]] then a preset says to copy it
  first, an empty key to save there first; [[G#4]] again goes back to saving.
- **Naming waits for you:** the save map doesn't close by itself, and the page buttons, KNOB 3–4 and the other keys do nothing until
  you're done or cancel.
- **Two scenes can share a name** you type; only copies are numbered.
- **On a few FM-1s** whose key 10 still holds a sound from a first 0.3 start that was cut short, names are kept until
  the FM-1 is switched off: the screen says "kept until power-off" after naming.

### From 0.4

- **Your banks are numbered 3 to 8** since 0.5: 0.4's bank 1 is bank 3, its 6 is 8, and SEL picks them with the scene
  keys instead of the gesture keys. Your scenes are where they were, and 0.4 still reads them.
- **Your scenes are named by their 0.4 number** the first time 0.5 starts: 0.4's 1.1 is 3.1, named WAS 1.1, so the
  header reads "3.1 WAS 1.1". Saving over it keeps the name; [rename it](#name-a-scene) in the save map.
- **The presets moved:** Bare is 1.1 (P16 before), Niagara 1.2 (P1), Embers 2.8 (P2); the rest kept their keys.

### From 0.2

- Scenes on keys 9–12 moved to empty keys 1–8, their own bank's first, then your other banks if needed (the screen says how many); none is written over. 0.2's presets that 0.3
  doesn't keep (Eerie, Glass, Tanpura, Whistle, Cathedral, Metal) are in bank 8, keys 1–6 (8.1 to 8.6); Heaven is now Sibyl, Clean
  is Bare. Feedback moved to KNOB 1 on Life, Cross-mod to KNOB 4 on Mods, Tune to KNOB 2 on Setup 2; HOME opens
  Drones, FX opens Space.
- Updating straight from 0.2 to 0.5, your scenes are named as 0.2 showed them ("WAS A1"), a moved one by the key it
  was on ("WAS A10"), and 0.2's presets by their names (EERIE to METAL).
