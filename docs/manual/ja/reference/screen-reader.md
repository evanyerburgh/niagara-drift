---
title: 画面を聴く
intro: 画面が見えないプレイヤーのための、FM-1 Screen Reader
---

<!-- SPDX-License-Identifier: GPL-3.0-only -->

<!-- github -->
AIで翻訳したページです。英語版：[Hearing your screen](../../reference/screen-reader.md)
<!-- /github -->

## 画面を聴く {#hearing-your-screen}

Niagara Driftは、画面が見えないプレイヤーのために、画面に表示されているものを読み上げられます。

## Screen Reader {#screen-reader}

Charles Vestalの[FM-1 Screen Reader](https://charlesvestal.github.io/fm1-reader/)は、それを読み上げるWebページです。
詳しいことや、読み上げられるほかのファームウェアについては、[そのガイド](https://github.com/charlesvestal/fm1-reader#readme)
（英語）を見てください。

<img class="diagram" src="../../media/reader-ja.svg" alt="">

1. FM-1をUSBでパソコンにつなぎます。
2. ChromeかEdgeでScreen Readerを開き、Connectをクリックします。
3. 聴きます。Screen Reader自身の音声で読み上げるか、言葉をお使いのスクリーン・リーダー（VoiceOver、NVDA、JAWS、TalkBack）に渡します。

## 読み上げる内容 {#what-it-says}

<img class="shot" src="../../media/r-reader-0.png" width="240" alt="">

ここに示したPitchページなら、開いたときにこう読み上げます。「Pitch page. Drone 1: Pitch D3, resonance 25. Drone 2: Pitch A3,
resonance 25.」

| いつ | 読み上げる内容 | 例 |
|---|---|---|
| **ページが開いたとき** | その名前とノブ | 「Pitch page. Drone 1: Pitch D3, resonance 25. Drone 2: Pitch A3, resonance 25.」 |
| **ノブを回したとき** | その名前と値 | 「Drone 1 resonance 28」 |
| **キーをタップしたとき** | 設定したもの | 「Drone 1 band-pass filter」 |
| **選択肢がいくつもあるキーを最初に押したとき** | 今の設定。まだ何も変わりません。聞こえていないときは、その理由も | 「Sub I -1 oct」「Sub I -1 oct, turn up sub, EDIT page 2」 |
| **PLAY、シーン、ジェスチャー** | 始まったもの、または移っている途中のもの | 「Play」「to bank 2 key 8 EMBERS」「wash」 |
| **保存マップ** | することと、バンクのシーン。続いて確認や結果 | 「Save map. Save, tap a scene to save to. G#4 name, A#4 copy, C#5 move, D#5 delete. Bank 3: scene 1, 3.1, playing; scene 2, empty; …」「Replace 3.1? SEL replace, F#5 cancel」 |
| **シーンに名前を付けるとき** | 名前を1文字ずつと操作。続いて、KNOB 1を回すとその文字、KNOB 2で動かすと位置、文字を消したり取り消したりすると名前全体 | 「Naming 3.1: D U S K. KNOB 1 letter, KNOB 2 cursor, D#5 erase letter, SEL + D#5 clear, SEL done, F#5 cancel」「K, place 4」「Named DUSK」 |
| **尋ねたとき** | 画面のすべて：ページ、演奏中かどうか、サウンド | 開いたときのページの内容、続いて「Playing, on its way to bank 1 key 3 ETHERSHIP. Swell on.」 |

例は、Screen Readerが読み上げる言葉そのものです（英語）。お使いのスクリーン・リーダーでは、発音が異なることがあります。
