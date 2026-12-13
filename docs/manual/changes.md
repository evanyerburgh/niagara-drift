---
title: What's new
intro: What you need to know about each version, newest first
description: "What's new in Niagara Drift: what to know about each version, newest first."
---

<!-- SPDX-License-Identifier: GPL-3.0-only -->

For every change in detail, see [the changelog](../../CHANGELOG.md) on GitHub.

## 0.5 {#v05}

Saving is revamped: tap [[SAVE]] and the screen shows where your sound will go, and you can name your scenes. The
banks moved to the left of the keyboard. Your sounds and scenes come with you, on the same keys.

### What moved {#what-moved}

The banks moved from the right of the keyboard to the left. Before 0.5 you held [[SEL]] and tapped one of the
eight gesture keys on the right. Now you hold [[SEL]] and tap one of the first eight white keys on the left, the same
keys your scenes are on.

Before 0.5:

<img src="../img/keys-banks-before-0.5.png" width="720" alt="Before 0.5: the eight gesture keys on the right picked out, banks 1 to 6, then the presets 1 to 8 and 9 to 16">

In 0.5:

<img src="../img/keys-banks.png" width="720" alt="In 0.5: the first eight white keys on the left picked out, the presets 1 and 2, then banks 3 to 8">

Everything that's in a new place:

| What | Before 0.5 | In 0.5 |
|---|---|---|
| Your banks | [[SEL]] + a gesture key on the right (Tick to Shift), banks 1–6 | [[SEL]] + white key 3–8 on the left ([[A3]] to [[F4]]), banks 3–8 |
| The presets' banks | [[SEL]] + Clean or Wash, the last two keys | [[SEL]] + white key 1 or 2, the first two keys ([[F3]], [[G3]]) |
| Bare | P16, [[SEL]] + its key | [1.1](reference/presets.md#bank-1), [[HOME]] + [[F3]] from any bank |
| Niagara, Embers | P1, P2 | 1.2, 2.8 |
| The other presets | P3 to P15 | The same keys: 1.3 to 2.7 |
| Saving | Hold [[SAVE]], tap a key | Tap [[SAVE]], then a key (holding still works) |
| A changed sound | "changed" in the header | An asterisk: "1.2 NIAGARA*" |

Your scenes kept their keys, and their bank's number went up by two: your bank 1 is now bank 3. The first time 0.5
starts, each one is named by its old number, so your old 1.1 reads "3.1 WAS 1.1". [Pick a bank](reference/scenes.md#pick-a-bank)

### Saving {#saving}

Tap [[SAVE]]: the screen lists the bank you're on, a row for each scene key. Tap a key and your sound is saved there.
A key that already holds a scene asks first, and [[SEL]] replaces it. To save into another of your banks, hold [[SEL]]
and tap its key while the list is up. [Save a scene](reference/scenes.md#save-a-scene)

### Names {#names}

Right after saving, tap [[G#4]] to name the scene: KNOB 1 picks the letter, KNOB 2 moves along, [[SEL]] when done.
Up to 10 letters, shown in the header. Saving over a named scene keeps its name. [Name a scene](reference/scenes.md#name-a-scene)

### Also new {#also-new}

- **Copy, move and delete** a scene: tap [[SAVE]], then [[A#4]], [[C#5]] or [[D#5]]. [Copy a scene](reference/scenes.md#copy-a-scene)
- **The SEL map:** hold [[SEL]] a moment to see the bank's scenes, the gestures and the battery. [The map](reference/scenes.md#map)
- **The scene keys' lights:** the scene you're on is lit, and dims once you change the sound.
- **The battery:** its bars on the SEL map, and "batt low" or "batt empty" in red in the header when it runs down.

## 0.4.2 {#v042}

Recording over USB keeps the bass, even while the FM-1 plays on its speaker, so headphones aren't needed for it. The
FM-1's screen shows an install as it happens. [Record into a computer](recipes/performing.md#record)

## 0.4.1 {#v041}

Fixes for 0.4: no dropouts on the heaviest sounds, MASTER turns without clicks, and the loop records a MIDI keyboard's
notes. Wander with the drones far apart now plays a different melody, moving both ways.

## 0.4 {#v04}

- **Strings** that ring in sympathy with the drones, on [[FX]]'s third page. [Strings](reference/space.md#strings)
- **Six engines** for each drone: [[SEL]] + KNOB 1 or 3 on Osc picks Wave or an engine. [Engines](reference/osc.md#engines)
- **Noise** of its own for each drone, on two new pages after [[ENV]]. [Noise](reference/life.md#noise)
- **FX LFO:** the LFO moves the delay and the reverb, on [[LFO]]'s second page. [FX LFO](reference/lfo-pages.md#fx-lfo)
- **Black keys** open their list on the first press, and the sound takes the choice you rest on. The SEL-held key map
  is gone. [Black keys](reference/black-keys.md)
- **One drone at a time:** stopped, [[HOME]] + [[PLAY]] starts drone I alone and [[SEL]] + [[PLAY]] drone II.

## 0.3.1 {#v031}

- **Drone I out on its own:** [[HOME]] + [[PLAY]] fades drone I out and back in, beside [[SEL]] + [[PLAY]] for drone II.
- **[[SEL]] + a pitch knob turned quickly** sweeps freely between the notes; turned slowly it still moves a cent a click.
- **The manual in Japanese.**

## 0.3 {#v03}

A new look on every page, and much moved. If you're coming from 0.2:

- **Sixteen presets** in two banks replace 0.2's twelve. 0.2's presets that 0.3 doesn't keep (Eerie, Glass,
  Tanpura, Whistle, Cathedral, Metal) are in your bank 6, now bank 8. [Presets](reference/presets.md)
- **Eight gestures:** Tick, Chord, Snarl and Stutter on white keys 9–12, as deep as you press, beside Weight, Shift,
  Clean and Wash on 13–16. Scenes are on keys 1–8, and your scenes from keys 9–12 moved to empty keys. [Gestures](reference/gestures.md)
- **Banks by number** instead of letters: your banks A, B and C are 1, 2 and 3 (since 0.5, 3, 4 and 5).
- **Pages:** [[HOME]] opens Drones, the levels and cutoffs, and [[FX]] opens Space. Feedback moved to KNOB 1 on Life,
  Cross-mod to KNOB 4 on Mods, Tune to KNOB 2 on Setup 2.
- **Eleven Tunings** on Setup 2: the pitch knobs land on the Tuning's notes. [Tunings](reference/setup.md#tunings)
- **The installer** saves your sounds and scenes before it installs.

## 0.2.1 {#v021}

Installs and going back to M-VAVE's firmware (V16 or V15) work on every FM-1, including the newer ones that 0.2
couldn't save on. [Help](help.md)

## 0.2 {#v02}

- **Presets and gestures:** twelve presets to play from, and four gestures (Weight, Shift, Clean, Wash) on the top
  keys: hold one in, or tap it to stay. [Gestures](reference/gestures.md)
- **Scenes in banks,** and pressing a scene key harder moves the sound into it; let go and it glides back.
  [Press a new scene key](reference/scenes.md#press-a-new-scene-key)
- **Pitch lock** (black key 4), on at start: the pitch knobs and scenes leave the pitch alone.
- **The left encoders:** SELECT is the LFO rate, ALGORITHM Movement, PRESETS Gesture time; OCT− and OCT+ pick the
  LFO's waves.
