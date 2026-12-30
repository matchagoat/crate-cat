<p align="center">
  <img src="docs/images/title.gif" width="960" alt="Pixel art of a record shop at night: a neon Crate Cat sign, a record rising out of a crate, a spinning turntable and a black cat">
</p>

<h1 align="center">Crate Cat</h1>

<p align="center">
  <b>One click finds you a random old record and turns it into 7 samples you can play.</b><br>
  Free plugin for Ableton Live, FL Studio, Logic and other music software. Mac and Windows.
</p>

<p align="center">
  <a href="#get-it"><img src="docs/images/button-download.png" height="42" alt="Download"></a>
  &nbsp;
  <a href="#how-it-works"><img src="docs/images/button-how.png" height="42" alt="How it works"></a>
  &nbsp;
  <a href="#questions"><img src="docs/images/button-faq.png" height="42" alt="Questions?"></a>
</p>

<p align="center"><img src="docs/images/divider.png" width="960" alt=""></p>

## How it works

<table>
  <tr>
    <td width="33%"><img src="docs/images/step-dig.gif" alt="Animation: the cat watches records come out of a crate"></td>
    <td width="33%"><img src="docs/images/step-chop.gif" alt="Animation: a waveform is cut into seven coloured pads"></td>
    <td width="33%"><img src="docs/images/step-drop.gif" alt="Animation: samples are dragged onto a track in a song"></td>
  </tr>
  <tr>
    <td valign="top">Press <b>NEXT RECORD</b>. The cat digs up a random record. You can tell it what you like, for example <i>soul from the 60s</i>.</td>
    <td valign="top">Crate Cat listens to the record and cuts out <b>7 good parts</b>: loops, a drum break and a surprise.</td>
    <td valign="top">Play the parts with your keyboard, or <b>drag them into your song</b>. They follow its tempo.</td>
  </tr>
</table>

That's all. Don't like the record? Press the button again.

## What you see

<p align="center">
  <img src="docs/images/main.png" width="880" alt="The Crate Cat window with five numbered areas: display, tempo, pads, mixer and tone">
</p>

| No. | Area | What it is for |
|:-:|---|---|
| **01** | **Display** | The record that is playing. The small flags show where each pad starts. Drag them to pick another spot. |
| **02** | **Tempo** | **SYNC** on: the record follows your song. **SYNC** off: it plays at its own speed. |
| **03** | **Pads** | Your 7 samples. Click to play, press the dice for a new one, drag **WAV** or **MIDI** into your song. |
| **04** | **Mixer** | Turn the singing, drums, bass or music of the record on and off (Mac only for now). |
| **05** | **Tone** | Make it higher or lower, darker or brighter. **TAPE** makes it sound like a record spun faster or slower. |

## What it can do

<table>
  <tr>
    <td width="33%" align="center" valign="top"><img src="docs/images/icon-filter.png" width="72" alt=""><br><b>Find your sound</b><br>Choose country, years, style and how well known a record is. Or leave it all to luck.</td>
    <td width="33%" align="center" valign="top"><img src="docs/images/icon-dice.png" width="72" alt=""><br><b>Roll again</b><br>Every pad has a dice. One click and it holds another part of the record.</td>
    <td width="33%" align="center" valign="top"><img src="docs/images/icon-sync.png" width="72" alt=""><br><b>Stay in time</b><br>Loops match the tempo of your song, and the key if you want.</td>
  </tr>
  <tr>
    <td align="center" valign="top"><img src="docs/images/icon-stems.png" width="72" alt=""><br><b>Take it apart</b><br>Only the drums? No singing? Split any record into four layers (Mac only for now).</td>
    <td align="center" valign="top"><img src="docs/images/icon-drag.png" width="72" alt=""><br><b>Drag and drop</b><br>Pull samples straight onto a track, as sound or as notes.</td>
    <td align="center" valign="top"><img src="docs/images/icon-file.png" width="72" alt=""><br><b>Use your own music</b><br>Drop any audio file on the window. It gets chopped the same way.</td>
  </tr>
</table>

| Tell the cat what to dig for | Record a beat in the sequencer |
|---|---|
| ![Filter page with country, years, popularity and style](docs/images/filters.png) | ![Sequencer with a two-bar take on seven tracks](docs/images/sequencer.png) |

<p align="center"><img src="docs/images/divider.png" width="960" alt=""></p>

## Get it

> **The first release is on its way.** The installers will show up on the [releases page](../../releases).
> Until then you can [build Crate Cat yourself](#for-developers).

| Your computer | File to download |
|---|---|
| **Mac** with Apple chip (M1 or newer), macOS 14 or newer | `CrateCat-…-mac.pkg` |
| **Windows** 10 or 11, 64-bit | `CrateCat-…-windows-setup.exe` |

**Your computer will warn you the first time.** That is because the installers are not signed yet. This is how you open them:

- **Mac:** double-click the file once, then go to *System Settings → Privacy & Security* and click *Open Anyway*.
- **Windows:** click *More info*, then *Run anyway*.

## First steps

1. **Open Crate Cat** in your music software, like any other instrument. Can't find it? Let the software scan for new plugins.
2. **Connect Discogs.** That is the free record database the cat digs in. Click the gear, then **Setup …** and follow the button there.
   You need a free Discogs account and paste in one code (a "token"). It takes about a minute, and only once.
3. **Press NEXT RECORD** and play the pads with your mouse or the keys `Q W E R` and `A S D`.

Just want to try it? Skip step 2 and drop one of your own audio files on the window.

## Questions

<details>
<summary><b>Is it really free?</b></summary>
<br>

Yes. Crate Cat is free and open source. Nobody asks you for money or an account, apart from the free Discogs account.
</details>

<details>
<summary><b>Can I release music I make with it?</b></summary>
<br>

Not just like that. The samples come from other people's records, and the rights belong to the artists, writers and labels.
Sketch and practise as much as you like. Before you release something, get permission for every sample or replace it with your own sounds.
</details>

<details>
<summary><b>Where does the music come from?</b></summary>
<br>

Crate Cat picks a record on Discogs and downloads the audio from YouTube with a tool called yt-dlp. YouTube's Terms of Service do not
allow downloading without permission. Whether and how you use this is your own responsibility.
</details>

<details>
<summary><b>What happens to my Discogs token?</b></summary>
<br>

It stays on your computer and is only ever sent to Discogs. Please never post it anywhere.
</details>

<details>
<summary><b>The downloads stopped working. What now?</b></summary>
<br>

Click the gear, then **Setup …** and press **INSTALL** or **UPDATE** next to yt-dlp. It needs an update now and then.
</details>

<details>
<summary><b>What do all these words mean?</b></summary>
<br>

| | |
|---|---|
| **Sample** | A short piece of a recording that you use in your own song |
| **Crate digging** | Searching through boxes of old records for good samples |
| **Chop** | A piece cut out of a record |
| **Loop** | A piece that repeats without a gap |
| **Break** | A part of a record where mostly the drums play |
| **BPM** | How fast a song is, in beats per minute |
| **DAW** | Music software such as Ableton Live, FL Studio or Logic |
| **VST3, Audio Unit** | The two plugin formats. The installer takes care of this. |

</details>

<details>
<summary><b>What gets installed?</b></summary>
<br>

| | macOS | Windows | |
|---|---|---|---|
| **yt-dlp** | included | included | downloads the audio of the chosen record |
| **ffmpeg** | optional | included | converts downloads into a format Crate Cat can open |
| **Stem engine** | included | not yet available | ONNX Runtime and the HTDemucs model |

yt-dlp needs an update now and then. If downloads stop working, press **INSTALL** or **UPDATE** next to it in Setup.

</details>

Something else? [Open an issue](../../issues/new/choose) and tell us your system and your music software.

<p align="center"><img src="docs/images/divider.png" width="960" alt=""></p>

## For developers

<details>
<summary><b>Build it yourself</b></summary>
<br>

You need CMake and a C++ compiler. CMake downloads JUCE and the Signalsmith libraries on its own.

```sh
# macOS (Apple Silicon, Xcode command line tools and Ninja)
DIG_SKIP_STEM_TESTDATA=1 ./Tools/stem-deps.sh    # stem engine, ~200 MB
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target DIG_VST3 DIG_AU DIG_Standalone

# Windows (Visual Studio 2022)
cmake -S . -B build -A x64
cmake --build build --config Release --target DIG_VST3 DIG_Standalone
```

Tests: `./Tools/t.sh` builds and runs them. The installers are built by the workflows in `.github/workflows`.
Code comments are in German.

</details>

## License

Crate Cat is licensed under the [GNU Affero General Public License v3.0](LICENSE.md), because it is built on JUCE under its AGPLv3 option.

<details>
<summary><b>Third-party software</b></summary>

- JUCE (AGPLv3), VST3 SDK (MIT), Signalsmith Stretch and Linear (MIT), ONNX Runtime (MIT), HTDemucs / Demucs by Meta (MIT)
- Fonts: Barlow and Nunito Sans (SIL Open Font License 1.1), embedded in the plugin
- yt-dlp (Unlicense) is a separate program. The installers ship its official build.
- FFmpeg is a separate program as well; Crate Cat does not link against it. The Windows installer ships a minimal `ffmpeg.exe`
  (**LGPL-2.1-or-later**) that this repository's workflow builds from the unmodified source release pinned in `Tools/ffmpeg/VERSION`,
  with the script `Tools/ffmpeg/build.sh`: no external libraries, configured without `--enable-gpl`, `--enable-nonfree` and
  `--enable-version3`. The source archive is attached to every release next to the installer; tag, checksum and configure line
  are in `licenses/ffmpeg-NOTICE.txt`. The Mac installer does not ship ffmpeg.

The license texts are installed with Crate Cat, in its `licenses` folder.

</details>

Record data is provided by [Discogs](https://www.discogs.com). *This application uses Discogs’ API but is not affiliated with, sponsored
or endorsed by Discogs. ‘Discogs’ is a trademark of Zink Media, LLC.*
