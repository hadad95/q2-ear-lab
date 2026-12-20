# Ear Lab

Critical listening training for the Shanling Q2, as a Q2 Pod card app. It trains you to hear and name changes in frequency response, the skill behind reading a graph and hearing it, played with your own music.

It is built on published listener-training research, mainly Harman's (see [Research basis](#research-basis)). It is a training tool, not a game and not a hearing test. Results are reported the way the research reports them: a threshold in dB, at a stated frequency resolution, at 70.7% correct.

## Screenshots

<table>
  <tr>
    <td><img src="assets/screenshots/find-the-peak.png" width="375" alt="Find the peak: a scroll box at 2 kHz with up and down arrows, A and B above"></td>
    <td><img src="assets/screenshots/name-the-change.png" width="375" alt="Name the change, answered: the words in opposite pairs, warmer was right, a peak at 300 Hz, its curve shown"></td>
    <td><img src="assets/screenshots/spot-and-fix.png" width="375" alt="Spot and fix the EQ change: Gain being edited at -7.5 dB, your own filter at 1.26 kHz and its curve, Frequency, Gain and Check"></td>
    <td><img src="assets/screenshots/hear-a-graph.png" width="375" alt="Hear a graph: the V-shape curve, A and B, the curve's name in a scroll box with up and down arrows"></td>
  </tr>
  <tr>
    <td><img src="assets/screenshots/ab-check.png" width="375" alt="A/B check: a +6 dB peak at 1 kHz against flat, its name in a scroll box, matched in loudness"></td>
    <td><img src="assets/screenshots/result.png" width="375" alt="A run's result: +3.8 dB, You heard changes down to +3.8 dB, no-change trials spotted 4 of 4"></td>
    <td><img src="assets/screenshots/progress.png" width="375" alt="Progress: a level's threshold run by run over two weeks, falling from about 7 dB to under 4 dB"></td>
  </tr>
</table>

Drawn by Ear Lab's own code in the Q2's font, at the screen's 375 × 320, with example values.

## Requirements

- A Shanling Q2 running Q2 Pod 2.0.0 or later. Ear Lab uses Pod's `screen`, `audio2`, `volume` and `player` features.
- A microSD card in the Q2, with music on it (or use the built-in pink noise).
- Wired or Bluetooth IEMs or headphones.

## Install

1. Download `ear-lab.zip` from the [releases](https://github.com/hadad95/q2-ear-lab/releases), or build it (below).
2. Copy the `.ear-lab` folder to the root of the Q2's card, through a card reader or the Q2's USB storage mode. On the card it's `/mnt/mmc/.ear-lab/`. Q2 Pod 2.0.6 and later then moves it, with everything in it, to `/mnt/mmc/.q2/apps/ear-lab/`.

Then, on the Q2, open **Library → Apps → Ear Lab**.

To update by hand, copy what's in the new `.ear-lab` folder over what's in the old one, without deleting the old one first: your history is in it. If the card has `.q2/apps/ear-lab/`, that's the old one: Q2 Pod ignores a new `.ear-lab` folder beside it.

## Using it

The page lists:

| Row | What it does |
|---|---|
| **Sound source** | What the training plays: random songs from the whole card (the default) or a folder, the last song played, or pink noise (the easiest). |
| **Peak or dip?** | Part of the sound is turned up or down: which? |
| **Find the peak** | Find the range that's turned up: low, mid or high, the 10 octave bands, or the bass, mids or treble in fine steps (third octaves). |
| **Find the dip** | The same with a range turned down, which is much harder to hear. |
| **Name the change** | Warmer, brighter, more air, boxy, sibilant…: pick the word. Four levels: 4 basic words, 8 in opposite pairs, 9 for boosts, 8 for cuts. |
| **Spot and fix the EQ change** | A hidden peak or dip is applied: find it, then undo it with your own EQ. Scored on the error left. |
| **Hear a graph** | Hear what EQ curves sound like (V, U, bass shelf, a peak, a tilt) against flat; the wheel changes the curve. Practice, no score. |
| **A/B check** | Switch between flat and a test EQ, matched in loudness; the wheel changes the EQ. The first, No change, checks that switching is silent. |
| **Results** | Each level you've run: its last and best score, a progress chart, and your hardest bands or words. |
| **How it works** | Getting started, and a page on each mode. Each also shows by itself the first time. |
| **About** | The version, the controls, the listening level and the research basis. |

### In a run

| Key | Does |
|---|---|
| Wheel | Picks an answer (in Find the peak and the dip, it loops round from No change to the lowest band); in Hear a graph and the A/B check, the curve or EQ, looping round too; in Spot and fix the EQ change, chooses Frequency, Gain or Check, or sets the one being edited (a fast turn takes bigger steps) |
| Centre | Answers, or goes on; in Spot and fix the EQ change, edits the chosen box and finishes editing it, or checks |
| Play/Pause | Switches between A (flat) and B (with the EQ), at the same place in the song |
| `<` and `>` | Volume |
| Return | The menu: Resume, Play from the start, Another clip, or End. In Spot and fix the EQ change, while editing, it finishes editing first |

A run pauses your music and plays a 20 s excerpt from the middle half of a song, looping. A and B are matched in loudness (ITU-R BS.1770), so the answer is never "the louder one", and boosts are capped at +12 dB with headroom so nothing clips. Now and then (about one trial in 8) B is the same as A: answer **No change**, which is on every trial. These trials catch guessing, don't move your score, and the result shows how many you spotted. After each answer you see whether it was right, the true answer and the curve. When the run ends, your music is back, paused where it was.

Only bands the excerpt has enough energy in are asked about; when too few are, another excerpt is taken.

Difficulty adapts: a 2-down/1-up staircase on the gain (Levitt 1971), with smaller steps after the first two reversals. A run ends after 8 reversals (the screen shows them as Progress), and its score, the threshold, is the mean of the last 6: the smallest change you hear about 7 times in 10. After 20 minutes of listening, Ear Lab suggests a break: fatigue lowers scores.

## Files on the card

In `/mnt/mmc/.q2/apps/ear-lab/`, or `/mnt/mmc/.ear-lab/` before Q2 Pod 2.0.6:

| File | Holds |
|---|---|
| `history.csv` | One row per trial (run, time, mode, level, band, gain, Q, answer, correct, material), RFC 4180 CSV, for analysing on a computer. Results are read back from it. |
| `seen.txt` | Which help pages have been shown, so each shows by itself only once |
| `material.txt` | The material chosen on the Sound source row |
| `ear-lab.log` | A log of what Ear Lab did, capped in size. The Q2 has no shell, so this is how to debug on the device: include it in bug reports. |

## Research basis

1. Olive, "A Method for Training Listeners and Selecting Program Material for Listening Tests", AES Convention, 1994.
2. Olive, "A New Listener Training Software Application", AES 110th Convention, 2001, paper 5384 (Harman's *How to Listen*).
3. Olive, the Harman loudspeaker preference studies on trained and untrained listeners.
4. Bücklein, "The Audibility of Frequency Response Irregularities", JAES 29(3), 1981. Peaks are far more audible than dips, so dips are their own, harder mode.
5. Toole & Olive, "The Modification of Timbre by Resonances: Perception and Measurement", JAES, 1988.
6. Levitt, "Transformed Up-Down Methods in Psychoacoustics", JASA 49, 1971. The staircase.
7. ITU-R BS.1770, the loudness measurement standard. The A/B loudness match.
8. Corey, *Audio Production and Critical Listening: Technical Ear Training*, Focal Press. The EQ identification drill format and band layouts.

Ear Lab is not affiliated with Harman. Its levels and scores are its own; Harman's *How to Listen* level scale is not reproduced or claimed.

## Building

Ear Lab is C, cross-compiled for the Q2's MIPS CPU with clang and ld.lld, and linked against the Q2's own glibc, ALSA and FFmpeg 4.2 libraries.

You need clang, lld, make, zip and a host C compiler, plus curl, tar, dpkg-deb and unsquashfs for the sysroot. On Debian or Ubuntu (including WSL):

```sh
sudo apt install clang lld make zip curl dpkg squashfs-tools
tools/sysroot.sh    # once: the Q2's libraries from Q2 Pod 2.0.0, in ~/.cache/q2/sysroot
make                # builds dist/.ear-lab/ and dist/ear-lab.zip
```

`make` fetches FFmpeg 4.2's headers the first time (`tools/ffmpeg.sh`).

### Tests

```sh
make check      # host checks under ASan and UBSan
make check-q2   # the Q2 build under qemu-mipsel, against Q2 Pod's own libraries
```

- `make check` covers the page protocol and the hand-over with Pod (with a fake Pod), the filters against the RBJ cookbook, the BS.1770 loudness against EBU Tech 3341's cases, the A/B match and switching, the staircase's convergence on a simulated listener, the band-energy check, the word table, the scoring of Spot and fix the EQ change, the output writing every frame through short writes and underruns, the history CSV and results read back from it, and the break reminder.
- `make check-q2` needs `qemu-user` and `ffmpeg`. It decodes a test file in each format (FLAC, 96 kHz FLAC, MP3, AAC, ALAC, Opus, Vorbis, WavPack) with the Q2 build, then plays the A/B output into ALSA's file output.

## Credits

- Much of the audio, screen and hand-over code is adapted from [q2-attune](https://github.com/hadad95/q2-attune) v1.2.0; each file says where it came from.
- Text is drawn with [stb_truetype](https://github.com/nothings/stb) (public domain) and the Q2's own font.

## License

GPL-3.0. See [LICENSE](LICENSE).
