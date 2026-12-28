# Ear Lab

Critical listening training for the Shanling Q2, as a Q2 Pod card app. It trains you to hear and name changes in frequency response, the skill behind reading a graph and hearing it, played with your own music. **Tuning** then puts that to use: a listening test and ten sliders that set the Q2's EQ to your ears and the IEMs you're wearing.

It is built on published listener-training research, mainly Harman's (see [Research basis](#research-basis)). It is a training tool, not a game and not a hearing test. Results are reported the way the research reports them: a threshold in dB, at a stated frequency resolution, at 70.7% correct.

## Screenshots

<table>
  <tr>
    <td><img src="assets/screenshots/tuning.png" width="375" alt="Tuning sliders: the curve over the first six as cards, from Temperature to Overtones, with Bass texture selected at +3 dB"></td>
    <td><img src="assets/screenshots/find-the-peak.png" width="375" alt="Find the peak: the graph flat until the answer, A and B, and under them 2 kHz chosen with the wheel and where it is among the 10 bands"></td>
    <td><img src="assets/screenshots/name-the-change.png" width="375" alt="Name the change, answered: its curve on top, A and B, and under them Right, warmer, a peak at 300 Hz"></td>
    <td><img src="assets/screenshots/spot-and-fix.png" width="375" alt="Spot and fix the EQ change: your own filter at 1.78 kHz on the graph, A and B, Gain being edited at -7.5 dB, Frequency and Check"></td>
  </tr>
  <tr>
    <td><img src="assets/screenshots/hear-a-graph.png" width="375" alt="Hear a graph: the V-shape curve on a card, A and B with B playing, and under them the curve's name with up and down arrows"></td>
    <td><img src="assets/screenshots/ab-check.png" width="375" alt="A/B check: a +6 dB peak at 1 kHz against flat, B playing, its name and how A and B are matched in loudness"></td>
    <td><img src="assets/screenshots/result.png" width="375" alt="A run's result: +5.3 dB, You heard changes down to +5.3 dB, 18 trials, its no-change trial spotted, and under it what Centre and Return do"></td>
    <td><img src="assets/screenshots/progress.png" width="375" alt="Progress: a level's threshold over 14 runs, falling from about 8 dB to under 5 dB, and under it the runs, the last and the best"></td>
  </tr>
  <tr>
    <td><img src="assets/screenshots/calibrate.png" width="375" alt="Calibrate comparing 6.3 kHz against 5 kHz, 48% done: the test sound playing, and the Quieter, Same and Louder answers"></td>
  </tr>
</table>

Drawn by Ear Lab's own code in the Q2's font, at the screen's 375 × 320, with example values.

## Requirements

- A Shanling Q2 running Q2 Pod 2.0.0 or later. Ear Lab uses Pod's `screen`, `audio2`, `volume` and `player` features, and `eq` for Tuning.
- A microSD card in the Q2, with music on it (or use the built-in pink noise).
- Wired or Bluetooth IEMs or headphones.

## Install

**From the App Store:** with the Q2 on Wi-Fi, open **Library → App Store** and choose Ear Lab. Updates come from there too, and keep your history, profiles and calibrations.

**By hand:**

1. Download `ear-lab.zip` from the [releases](https://github.com/hadad95/q2-ear-lab/releases), or build it (below).
2. Copy the `.ear-lab` folder to the root of the Q2's card, through a card reader or the Q2's USB storage mode. On the card it's `/mnt/mmc/.ear-lab/`. Q2 Pod 2.0.6 and later then moves it, with everything in it, to `/mnt/mmc/.q2/apps/ear-lab/`.

Then, on the Q2, open **Library → Apps → Ear Lab**.

To update by hand, copy what's in the new `.ear-lab` folder over what's in the old one, without deleting the old one first: your history, profiles and calibrations are in it. If the card has `.q2/apps/ear-lab/`, that's the old one: Q2 Pod ignores a new `.ear-lab` folder beside it.

Removing Ear Lab from the Q2 deletes that folder, with your history and profiles: to keep them, copy the folder off the card first.

### Coming from Attune

Ear Lab replaces [Attune](https://github.com/hadad95/q2-attune). Its sliders, Calibrate and profiles are all here, under **Tuning**.

1. Install or update Ear Lab, and **open it once**. It copies Attune's profiles, calibrations and preview song, and leaves Attune's own files as they are.
2. Check that your profiles are in **Tuning → Profile**.
3. Only then remove Attune: that deletes its folder, with its profiles.

Ear Lab's sliders are not Attune's, so **they start at 0**. Your old sound, calibration included, is saved exactly as `/mnt/mmc/EQ/Ear Lab old - <profile>.txt`, which Pod's EQ page can import. If that file already holds another sound, it's kept, and the new one is `Ear Lab old - <profile> 2.txt`, and so on. Your calibrations carry over as they are, and Pod's EQ keeps playing what it did until you choose **Apply**, which first saves that EQ too, as `before_ear_lab.txt`.

The copy is made once, while Ear Lab has no profiles of its own. If you change or add a profile in Attune afterwards, **Bring from Attune**, at the end of the list of profiles, brings it as a profile of its own. Nothing you have in Ear Lab is replaced.

## Using it

Ear Lab opens on three rows:

| Row | What it opens |
|---|---|
| **Tuning** | Sets Pod's EQ to your ears and your IEMs: see [Tuning](#tuning). |
| **Training** | Learn to hear and name changes in tone: see [Training](#training). |
| **About** | The version, the controls, the listening level, the research basis and credits. |

### Training

| Row | What it does |
|---|---|
| **Find the range** | Opens these three: |
| → **Peak or dip?** | Part of the sound is turned up or down: which? |
| → **Find the peak** | Find the range that's turned up: low, mid or high, the 10 octave bands, or the bass, mids or treble in fine steps (third octaves). |
| → **Find the dip** | The same with a range turned down, which is much harder to hear. |
| **Name the change** | Warmer, brighter, more air, boxy, sibilant…: pick the word. Four levels: 4 basic words, 8 in opposite pairs, 9 for boosts, 8 for cuts. |
| **Spot and fix the EQ change** | A hidden peak or dip is applied: find it, then undo it with your own EQ. Scored on the error left. |
| **Just listen** | Opens these two, which have no score: |
| → **Hear a graph** | Hear what EQ curves sound like (V, U, bass shelf, a peak, a tilt) against flat; the wheel changes the curve. |
| → **A/B check** | Switch between flat and a test EQ, matched in loudness; the wheel changes the EQ. The first, No change, checks that switching is silent. |
| **Results** | Each level you've run: its last and best score, a progress chart, and your hardest bands or words. |
| **Sound source** | What the training plays: random songs from the whole card (the default) or a folder, the last song played, or pink noise (the easiest). |
| **How it works** | Getting started, and a page on each mode. Each also shows by itself the first time. |

#### In a run

| Key | Does |
|---|---|
| Wheel | Picks an answer (in Find the peak and the dip, it loops round from No change to the lowest band); in Hear a graph and the A/B check, the curve or EQ, looping round too; in Spot and fix the EQ change, chooses Frequency, Gain or Check, or sets the one being edited (a fast turn takes bigger steps) |
| Centre | Answers, or goes on; in Spot and fix the EQ change, edits the chosen box and finishes editing it, or checks |
| Play/Pause | Switches between A (flat) and B (with the EQ), at the same place in the song |
| `<` and `>` | Volume |
| Return | The menu: Resume, Play from the start, Another clip, or End. In Spot and fix the EQ change, while editing, it finishes editing first |

A run pauses your music and plays a 20 s excerpt from the middle half of a song, looping. A and B are matched in loudness (ITU-R BS.1770), so the answer is never "the louder one", and boosts are capped at +12 dB with headroom so nothing clips. Now and then (about one trial in 8) B is the same as A: answer **No change**, which is on every trial. These trials catch guessing, don't move your score, and the result shows how many you spotted. After each answer you see whether it was right, the true answer and the curve. When the run ends, your music is back, paused where it was.

Only bands the excerpt has enough energy in are asked about; when too few are, another excerpt is taken.

Difficulty adapts: a 2-down/1-up staircase on the gain (Levitt 1971), with smaller steps after the first two reversals. A run ends after 8 reversals (the screen shows them as Progress), and its score, the threshold, is the mean of the last 6 (or, for a run that stops at the smallest or the biggest change, that change): the smallest change you hear about 7 times in 10. After 20 minutes of listening, Ear Lab suggests a break: fatigue lowers scores.

### Tuning

The result is one PEQ preset for each profile. Nothing changes Pod's EQ until you choose **Apply**.

| Row | What it does |
|---|---|
| **Profile** | The profile in use: one per IEM, each with its own calibration and sliders. Opens the list to switch, add, rename or delete, and to **reset the calibration**: it's no longer used, but kept as the one before. Both deleting and resetting ask for a second press. |
| **Calibrate** | The listening test for the profile in use, with the date and strength of its calibration. |
| **Tuning sliders** | Ten sliders named for what you hear: see [Tuning sliders](#tuning-sliders). |
| **Apply** | Sends your calibration and sliders to Pod's EQ, and shows what that is set to now. The EQ it replaces, if it isn't Ear Lab's, is saved first as `/mnt/mmc/EQ/before_ear_lab.txt`, which Pod's EQ page can import to undo it. If that file already holds another EQ, it's kept, and the new copy is `before_ear_lab 2.txt`, and so on. |
| **Save to EQ folder** | Writes the preset to `/mnt/mmc/EQ/Ear Lab - <profile>.txt`, for Pod's EQ page to import. |
| **Sound source** | The song the sliders play, apart from Training's own Sound source: browse the card, or use the song playing now. **Play the song that's on instead** stops using the one you chose. With none chosen and nothing on, the sliders play a random song from the card. |
| **How it works** | A page or two on Calibrate and on the sliders. |
| **Put the old EQ back** | Sends that EQ back as it was, with the preamp you had picked, and turns it off again if it was off. Pod's own import sets the preamp to Auto, which can play louder. If Simple (3EQ) was on, turn it on again in Pod's EQ: an app can't. Shown while Pod plays an EQ from Ear Lab. |

#### Calibrate

About 5 minutes. Sit somewhere quiet, with your IEMs seated as usual. It's a loudness comparison, not a hearing test.

1. **First screen:** choose *Play the reference* and set a comfortable volume with `<` and `>`. When you leave Calibrate, the volume goes back to what it was.
2. **The test:** each comparison plays a sound and then a test tone, once by itself. Answer how the test tone sounded:

   | Key | Answer |
   |---|---|
   | `<` | Quieter |
   | Centre | Same |
   | `>` | Louder |
   | Play/Pause | Play the pair again |
   | Return | Menu: resume, start over, or leave. `<` and `>` set the volume there |

   A test left halfway can go on the next time you open Calibrate, until the Q2 restarts.

   Judge only loudness, not pitch or sharpness. Each comparison starts with a clear difference, then closes in from both sides, so *Same* is a useful answer: it shows where you stop hearing one.
3. **Result:** the correction's curve and its **Strength** (0–100%: 50% the first time, then as you last set it). A band you couldn't hear or judge is left as it is, and named at the top (more than three are only counted). The calibration is saved, but isn't on Pod's EQ until you apply it: **Apply to Pod's EQ** says *Not applied* until then. Centre on **Strength** opens it on a page of its own, where the wheel sets it. **Discard** asks for a second press, then brings back the calibration before.

How it works: 9 bands from 2 to 12.5 kHz, compared in 12 pairs. It stops there because many people can barely hear 16 kHz, and a tone that faint always seems quieter. Most pairs are neighbouring bands, which are easy to judge; 2, 4, 8 and 10 kHz are also compared with a 1 kHz reference, so errors can't add up along the chain. Each pair runs its own adaptive staircase, and all 12 results are solved together by least squares, so one misjudged pair is outvoted. The tones are sines with a gentle warble and a trace of narrow-band noise: steady and easy to judge, yet no single narrow dip in your IEMs decides a band. The correction is fitted with at most 8 peaking filters, boosts halved and capped at ±6 dB.

#### Tuning sliders

The **Tuning sliders** row pauses your music and plays the song chosen in **Sound source**, looping, through Ear Lab's own filters with your calibration. With none chosen, it plays the song you were listening to, from where you were, or a random song from the card if nothing was on. When you leave, your music waits, paused where it was.

The wheel moves between the sliders, two in a row, with **Apply to Pod's EQ** and **Reset all sliders** after the last. The reset asks for a second press, and leaves Calibration's Strength as it is. Centre opens the slider on a page of its own: the wheel steps it, a thin line on the curve shows the sound without it, and Centre or Return goes back. Play/Pause pauses the preview, and `<` and `>` set the volume.

**Hold Play/Pause for the options:** Apply to Pod's EQ, EQ preview, a reset for the slider you're on, Reset all sliders, and Save to EQ folder. Return, or holding Play/Pause again, closes them.

**EQ preview** switches your EQ off to compare. The plain side is matched to the EQ's loudness on the song that plays, so neither wins by being louder. **The sound is distorting. Turn a slider down** shows while the song's peaks are cut, which happens with some very loud songs and large settings. Pod's EQ cuts them the same way. If you turned the volume up and leave without applying, it goes back to what it was, so your music doesn't come back louder.

Each slider goes from −40 to +40 in single steps, and a step is always the same change in dB.

| Slider | − end | + end | Filter | At ±40 |
|---|---|---|---|---|
| Calibration | | | Your calibration's strength, shown when you have one | 0–100% |
| Temperature | Cool | Warm | Four high shelves, 33 Hz to 11.3 kHz: a tilt of the whole range | about ±4 dB at each end |
| Bass extension | Light | Deep | Low shelf, 70 Hz | ±10 dB |
| Bass texture | Tight | Punchy | Peak, 100 Hz | ±8 dB |
| Note thickness | Lean | Full | Peak, 200 Hz | ±4.8 dB |
| Vocals | Back | Forward | Peak, 650 Hz | ±5 dB |
| Overtones | Smooth | Vivid | Peak, 3 kHz | ±4 dB |
| Sibilance (low) | Soft | Crisp | Peak, 5.8 kHz | ±4 dB |
| Sibilance (high) | Soft | Crisp | Peak, 9.2 kHz | ±4 dB |
| Definition | Relaxed | Sharp | Wide peak, 7.5 kHz: tone only, not attack | ±4 dB |
| Air | Closed | Open | High shelf, 10 kHz | ±10 dB |

Training's **Name the change** has filters of its own, so a word there, such as warmer, isn't quite what a slider with the same word does.

## Files on the card

In `/mnt/mmc/.q2/apps/ear-lab/`, or `/mnt/mmc/.ear-lab/` before Q2 Pod 2.0.6:

| File | Holds |
|---|---|
| `history.csv` | One row per trial (run, time, mode, level, band, gain, Q, answer, correct, material), RFC 4180 CSV, for analysing on a computer. Results are read back from it. |
| `seen.txt` | Which help pages have been shown, so each shows by itself only once |
| `material.txt` | The choice in Training's Sound source |
| `profiles/<name>/sliders.txt` | A profile's sliders, in steps; its folder is named after it |
| `profiles/<name>/tuning.txt` | Its sliders in Attune, if it came from there. Kept, but no longer used. |
| `profiles/<name>/calib.txt` | Its calibration: date, strength, each band's result and any band not heard. `calib.txt.1` is the one before it; `calib_old.txt` is there only while your old Attune sound isn't in the EQ folder yet. |
| `profile.txt` | Which profile is in use |
| `preview.txt` | The path of the song chosen in Tuning's Sound source (shared by all profiles), and for a track of an album in one file, its place there and its title |
| `applied.txt` | The EQs Ear Lab has applied, newest first (up to 64 KB), so a later Apply doesn't save one of its own as if it were yours |
| `before.txt` | Which file in the EQ folder holds the EQ you had before Ear Lab's, and whether it was on: for **Put the old EQ back** |
| `attune.txt` | Which of Attune's profiles have been brought, and as they were then |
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

- `make check` covers the page protocol and the hand-over with Pod (with a fake Pod), the filters against the RBJ cookbook, the BS.1770 loudness against EBU Tech 3341's cases, the A/B match and switching, the staircase's convergence on a simulated listener, the band-energy check, the word table, the scoring of Spot and fix the EQ change, the output writing every frame through short writes and underruns, the history CSV and results read back from it, the break reminder, the slider mapping, Calibrate's staircases and solve (with a simulated listener), the profiles through power cuts, and the import from Attune. It also drives every screen that plays sound key by key, over a fake screen and sound (`tests/runs.c`).
- `make check-q2` needs `qemu-user` and `ffmpeg`. It decodes a test file in each format (FLAC, 96 kHz FLAC, MP3, AAC, ALAC, Opus, Vorbis, WavPack) with the Q2 build, then plays the A/B output, Tuning's preview and Calibrate's tones into ALSA's file output.

## Credits

- Tuning, and much of the audio, screen and hand-over code, come from [q2-attune](https://github.com/hadad95/q2-attune); each file says where it came from.
- Tuning is based on HiBy's MSEB. The sliders' filter values were read from the GPLv3 players Compás and SonixOS; they haven't been checked against HiBy's own.
- Calibrate is inspired by AudioDore's SoundEQ Dore; its test procedure and screens are Ear Lab's own.
- Ear Lab is not affiliated with HiBy or AudioDore.
- Text is drawn with [stb_truetype](https://github.com/nothings/stb) (public domain) and the Q2's own font.

## License

GPL-3.0. See [LICENSE](LICENSE).
