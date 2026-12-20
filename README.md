# Noise Suppression by Hiccup Audio

An Audio Unit for Logic Pro that takes noise out of vocal recordings: hiss, fans, air conditioning, mains hum, buzz, whine, pops, crackle and room echo. A VST3 comes along for other hosts.

![The window](docs/screenshot.png)

## Use it

1. Put it **first** on the vocal track, before any compressor or EQ.
2. **Play the track through once.** It works out the noise as it goes. From then on it cleans from the first note, and that is saved with your project.
3. Bounce.

| Control | What it does |
| --- | --- |
| **Hiss & fan** | How far to turn down hiss, fans, AC and whine. 15 to 25 dB sounds natural. |
| **Hum & buzz** | Subtracts 50 or 60 Hz hum and its buzz. It rebuilds the hum and takes it away instead of filtering, so 100% is safe for the voice. |
| **Pops** | Repairs electrical clicks and crackle. Lower it if a hard T or K loses its edge. |
| **Echo** | Turns down the room ringing on after and under the words. It works out the room by itself and leaves dry recordings alone. Above 60% the voice sounds closer and drier. |
| **Protect voice** | Higher keeps more breath and air. Lower removes more noise behind the words. |
| **Hear noise** | Plays only what is being removed. If you can make out words, turn something down. It is ignored when you bounce. |
| **Learn** | For tricky recordings: play a second or two where nobody sings, click Learn, then Stop. |
| **Start over** | Forgets the noise. Use it after putting a different recording on the track. |

Drag a number to change it, double-click to type, Option-click for the default.

The line shows what you are hearing: your voice, low notes on the left and high on the right. With Hear noise on, it shows the noise instead.

## Install

Every push to `main` builds an installer and puts it on the **Releases** page. Download the `.pkg` there and open it.

It isn't signed with a paid Apple Developer ID, so macOS stops it the first time. Open **System Settings > Privacy & Security**, scroll down and click **Open Anyway**. Then restart Logic. The plug-in is under **Audio Units > Hiccup Audio**.

## Good to know

- It adds about 0.12 s of delay, which Logic compensates for on playback. Don't sing live through it.
- It is made for noise that stays put. Traffic, other people talking and instruments bleeding in are different problems, and it mostly leaves them alone.
- Echo removal turns down the ringing tail. It can't undo the boxy colour of a very small room, or rescue a voice recorded across a large hall.
- If the noise changes partway through, Automatic follows within about ten seconds. Learned doesn't follow.

## For developers

    cmake -S . -B build && cmake --build build
    ctest --test-dir build

`source/engine` is plain C++ with no framework: `Declicker` (linear prediction, then least-squares interpolation), `HumRemover` (phase-locked harmonic model, median over 3 s), `SteadyNoise` (noise picture from a low quantile of 11 s, log-spectral gain with look-ahead), `RoomEcho` (decay model learnt from how sounds stop) and `Engine`, which chains them. `noise-suppression-render in.wav out.wav` runs it on a file.

The FFT, the WAV helpers, the typeface and the installer script come from [hiccup-core](https://github.com/davidjohnsonmp/hiccup-core), which every Hiccup Audio plug-in shares. CMake fetches it at the commit pinned in `CMakeLists.txt`. To try changes to it, configure with `-DFETCHCONTENT_SOURCE_DIR_HICCUP_CORE=/path/to/hiccup-core`.

The code is under the GNU AGPL v3, as the free JUCE licence requires. The typeface is based on Josefin Sans, under the SIL Open Font License (`fonts/OFL.txt` in hiccup-core).
