# Ear Lab: critical listening training for Q2 Pod

A Q2 Pod card app that trains you to hear and name changes in frequency response, the skill behind reading a graph and hearing it. It is built on published listener-training research, mainly Harman's, and played with your own music.

It is a training tool, not a game and not a hearing test. Results are reported the way the research reports them: thresholds in dB, at a stated frequency resolution and percentage correct. The research basis is listed in the README and on the app's About page.

Since 2.0.0 it also holds what was q2-attune, as **Tuning** (see [below](#tuning)). Attune is retired, and this repo is where that code lives now.

Repo `q2-ear-lab`, app id `ear-lab`, card folder `.ear-lab/`, binary `q2-ear-lab`.

## Working rules for this project

- Never open a pull request, on any repo, unless the user asks for one explicitly.
- Commit messages carry no Claude session link (no `Claude-Session:` trailer).
- Ask the user before creating a branch, and suggest a name.
- Ask before adding a script, tool or dependency that this plan doesn't name.
- Work phase by phase. At the end of each phase, stop with a short report: what works, what was tested on the Q2, and open questions.
- Keep it small. Reuse Pod's interfaces and q2-attune's code rather than building parallel ones.
- When graphify-out/graph.json exists in a repo, run `graphify query` before grepping it.

## Research basis

Each design decision below points to one of these. Don't add claims the sources don't make.

1. **Olive, "A Method for Training Listeners and Selecting Program Material for Listening Tests"** (AES Convention, 1994). This is the method: a self-administered, computer-automated program training listeners to identify spectral distortions added to music. It found that most of the variation within one listener's results comes from the program material, which is the basis for choosing revealing material.
2. **Olive, "A New Listener Training Software Application"** (AES 110th Convention, 2001, paper 5384). This is Harman's "How to Listen". It trains detecting, classifying and rating linear distortions, all signal processing is done natively, and difficulty adapts to the listener.
3. **Olive, trained vs untrained listeners** (Harman loudspeaker preference studies). Trained listeners were 3 to 27 times more discriminating and reliable. This is why training is worth doing.
4. **Bücklein, "The Audibility of Frequency Response Irregularities"** (JAES 29(3), 1981). Peaks are far more audible than dips of the same size. So peaks are taught before dips, and dips are a separate mode.
5. **Toole & Olive, "The Modification of Timbre by Resonances: Perception and Measurement"** (JAES, 1988). This gives the audibility thresholds of resonances as a function of frequency, Q, amplitude and program material. Difficulty steps follow these variables.
6. **Levitt, "Transformed Up-Down Methods in Psychoacoustics"** (JASA 49, 1971). The 2-down/1-up staircase, which converges on 70.7% correct and is used to estimate thresholds.
7. **ITU-R BS.1770**, the loudness measurement standard. A and B are matched in loudness, so the answer is never "the louder one".
8. **Corey, *Audio Production and Critical Listening: Technical Ear Training*** (Focal Press). A reference for the EQ-identification drill format and band layouts.

## What Pod and Attune give it

Read before relying on any detail: Pod's `docs/librespot.md` (the card app API) and `docs/internals.md` (Card apps, Q2 Shelf / Card games). Also read the q2-attune repo: its DSP code, full-screen UI, input handling, `run` launcher and logging.

- **Manifest `q2app`:** `name=Ear Lab`, `row=library`, `wifi=0`, `audio=2`, `player=1`, as Attune's. Training needs the sound to itself. With `audio=2` (internals, "A game that switches the sound") a run pauses Pod's player (`player=1`), then writes `game` to `/tmp/q2-ear-lab.audio`; Pod stops the queue keeping its place, and answers in the same file with the output device (`plughw:0,0`, `plug:bluealsa`, or `usb`) and, on Bluetooth or USB, the volume. At the end the run closes its PCM and writes `music`, and the queue comes back paused where it was; a crash or Return held gives it back the same way. (`audio=1` was the first choice, but it stops the player and leaves it stopped after the run.) Volume goes through `/tmp/q2-ear-lab.volume`; Pod holds it to the user's Maximum volume itself.
- **Page:** lists served over Q2SPOT/1. The first has three rows, **Tuning**, **Training** (the modes, Sound source, Results and How it works) and **About**. `screen` rows start full-screen runs. Input arrives as datagrams.
- **Decoding:** in the process, with the Q2's own FFmpeg 4.2 libraries (libavformat, libavcodec, libswresample), as Attune's `sound.c` does, resampled to stereo at 48 kHz: Attune's rate, and the rate BS.1770 specifies its K-weighting at. Phase 0 confirmed under qemu, against Pod 2.0.0's libraries (libavcodec 58.54.100), that FLAC (44.1 and 96 kHz), MP3, AAC, ALAC, Opus, Vorbis and WavPack files decode (`tests/q2_decoders.c`); APE and DSD decoders are present too. There is no libopus, only FFmpeg's own Opus decoder. Missing formats are skipped and logged, never shown as an error mid-session.
- **Memory:** the excerpt is held as s16 (20 s of stereo at 48 kHz is 3.8 MB; float would be 7.7 MB) and converted a block at a time. The heap stays under 8 MB, as Attune's preview does, checked under qemu.
- **Player state (`player=1`):** the "Last song played" source reads the path of the song that was playing (and its CUE bounds) from `/tmp/q2-player`, as Attune's `playing_song` does.
- **Caps:** check `/tmp/q2-addon.caps` for `screen`, `audio2`, `volume` and `player`. Show a "needs newer Q2 Pod" page when something is missing.

Shared with Attune: biquad filters (RBJ peak and shelf), the curve drawing, the screen and input layer, the theme, the log, the sound handover and decoding. These were copied from q2-attune into this repo, each file noting the Attune version it came from. With Attune retired, this copy is the only one kept up.

## Program material

- **Sources**, chosen on Training's Sound source row and kept in `.ear-lab/material.txt` until changed:
  - **Library:** random tracks from the whole card (the default), or from a folder the user picks in a folder browser ("Use this folder"). Hidden and system folders are left out. A saved folder that is gone or off the card falls back to the whole card.
  - **Last song played:** the song Pod's player has playing or paused, read before the run takes the sound.
  - **Pink noise:** the easiest material, offered for beginners. Made in the app, no file.
- **Excerpts:** 20 s from a random point in a track's middle half, avoiding intros and fades; tracks under 30 s are skipped. Played in a loop with a 50 ms crossfade at the loop point.
- **Revealing material (every source):** after an excerpt loads, measure its long-term third-octave levels (28 bands, 31 Hz to 16 kHz). A band is asked about only if its thirds hold at least the excerpt's average level minus 20 dB. When too few bands are revealed, take another excerpt. A band is never asked twice in a row. The threshold is a starting value to tune by testing. Every skip is logged.
- No music is bundled with the app.

## Playback and A/B

- Decode once, then run both versions live: Flat, and the EQ'd one through the trial's filter. Each block is computed for both, and the output crossfades between them over about 20 ms.
- **Instant switching:** a key toggles A and B at the same place in the excerpt. There is never a restart or a gap.
- **Loudness matching:** A and B are matched in loudness (BS.1770, K-weighted, over the whole excerpt), computed once per trial. The louder one is always turned down, never the quieter one up: B for a boost, A for a cut.
- **Safe levels:**
  - Boosts are capped at +12 dB, with headroom taken so peaks stay at or below −1 dBFS. Within a run the headroom only grows, so A's level does not jump between trials. The internal processing is float; the output clamps and counts any clipped sample in the log as the safety net (no limiter, since the headroom covers the whole excerpt).
  - The app never sets the volume above the user's Max Volume.
  - After 20 minutes it suggests a break; fatigue lowers scores. Listening is counted across runs (in `/tmp`); a pause of 5 minutes or more, between runs or in one, starts the count again. The reminder comes at the next trial's start (in the A/B check and Hear a graph, when it's due), pauses the excerpt, and offers Centre to go on or Return to leave.

## Modes

A run fixes the number of choices, the Q and, for bands, the resolution; its staircase moves the gain. The number of choices stays fixed within a run because it sets the chance level (1/3 against 1/10), and a staircase that changed it would no longer converge on a comparable 70.7% point. Thresholds are reported per resolution.

1. **Peak or dip?** One octave-wide band (Q 1.41, centred on one of the 8 octaves from 63 Hz to 8 kHz) is boosted or cut. Answer which one it is. The gain starts at ±12 dB and goes down to ±1.5 dB, in steps of 3 dB until the second reversal, then 1.5 dB.
2. **Find the peak** (Harman's band identification). Flat against EQ; pick the band.
   - The resolution is chosen per run, one row each under "Find the peak": 3 bands (low, mid, high: 125 Hz, 1 kHz, 8 kHz), the 10 octave bands (31 Hz to 16 kHz), or the 7 third-octave bands of one region (low 63–250 Hz, mid 500 Hz–2 kHz, high 2.5–10 kHz). When a run ends at the bottom of its gain range, the result suggests a finer level.
   - The gain starts at +12 dB and goes down to +3 dB, in steps of 3 dB until the second reversal, then 1.5 dB.
   - Q is 1.41 (about an octave) for the 3-band and octave levels and 4.32 (a third of an octave) for the third-octave levels.
3. **Find the dip.** The same task with cuts, with the same five levels. Bücklein found dips much harder, so the gain starts at −15 dB, may go to −18 dB, and goes down to −3 dB as for peaks.
4. **Name the change.** A change is applied, such as warmer, brighter, more air, boxy or sibilant, and you pick the word. Afterwards the frequency and the curve are shown. Its word-to-filter table is Ear Lab's own, kept in one table in the code: it starts from Attune's slider words and filters (both ends of each: brighter/darker, fuller/thinner, warmer/clearer, more/less air…), and adds words those had no slider for, such as boxy, nasal and sibilant (a boost). Each word's filter is a starting value, to be checked by ear.
   - The table: brighter/darker (Attune's tilt: shelves at 1 kHz, Q 0.5, the level split between them), more/less rumble (low shelf 60 Hz), fuller/thinner (120 Hz, Q 1), warmer/clearer (300 Hz, Q 1), more/less presence (2 kHz, Q 1), edgier/smoother (4 kHz, Q 1.4), sibilant/less sibilant (7 kHz, Q 3), more/less air (high shelf 10 kHz, Q 0.7); Ear Lab's own: boxy (a peak at 500 Hz, Q 1.4) and nasal (a peak at 1 kHz, Q 2).
   - Four levels, each a run with its words fixed: 4 words (brighter, darker, fuller, thinner), 8 opposites (those and warmer/clearer, more/less air), 9 boosts, and 8 cuts. The staircase moves the change's gain (a tilt's span) from 9 dB, between 1.5 and 12 dB.
   - Only words whose range the excerpt reveals are asked about (a peak's octave at least, a shelf's side of its frequency).
5. **Spot and fix the EQ change.** A hidden peak or dip is applied. Correct it with your own filter: the wheel sweeps the frequency, Centre switches to gain, and the wheel then sets the gain. You're scored on the remaining error (the RMS of the combined response across the band), and each attempt goes in the history. Nothing is exported, to Tuning either: the correction undoes a change the app made up, so it says nothing about the user's IEMs.
   - The hidden change: a peak or dip of 6, 9 or 12 dB, Q 1.41, at a sixth-of-an-octave step from 63 Hz to 8 kHz that the excerpt reveals. The correction is a peak filter of the same Q, its frequency on the same grid (31 Hz to 16 kHz) and its gain in 0.5 dB steps up to ±12 dB, so a perfect fix is possible. B plays both, matched in loudness again after each change.
   - Centre steps through Frequency, Gain and Check; on Check, the wheel goes back to Frequency.
   - The score: the RMS of the combined response from 31 Hz to 16 kHz against the hidden change's own, as the share removed. "Fixed" means at most a quarter left (a sixth of an octave off, or 2 dB short, still counts; half an octave off doesn't). The end of a run shows the average share removed and how many were fixed. In the history: band and gain are the hidden change's; answer is the correction and the error left; correct is fixed.
6. **Hear a graph.** A curve shape is shown and played, as a practice mode with no score: V-shape, U-shape, a bass shelf, an 8 kHz peak, a downward tilt. Switch between Flat and the shape. It is the A/B check's screen with these shapes: the wheel picks the shape, matched in loudness, with the turn-down only growing so A's level stays put.

**Adaptive difficulty:** Levitt's 2-down/1-up staircase on the gain. Smaller steps after the first two reversals. A run ends after 8 reversals. The threshold is the mean of the last 6 reversals. A run also ends after 3 answers that would move past the easiest or the hardest gain (the result then says "or less" or "over"), or after 80 trials.

**Answering:**
- The wheel moves through the choices.
- Centre answers.
- Play/Pause toggles A and B.
- `<` and `>` (the side keys) set the volume, as in Attune: they are the only keys left for it, and the loudness match's headroom can lower the level.
- Return pauses, offering Resume, Play from the start, or End.

After each answer, show whether it was right, the true answer, and the curve.

## Tuning

The first row of the main page, moved in from q2-attune v1.2.1. It changes Pod's EQ, and only through **Apply**; training never does. It needs Pod's `eq` cap; without it, only this list says so, and training works as before.

- **Sliders** (`tuning.c`) and **Calibrate** are runs like the others: the same start, end, volume and break-reminder count (`run_begin`, `run_end`), and the same sound output (`output.c`, with the A/B player and the preview player on top). Calibrate puts the volume back.
- **A fair preview.** With EQ preview off, Sliders plays the song flat, at about the EQ's loudness: `loud_change` works it out over noise with music's usual balance, within 1 dB for about 95% of 56 songs with 60 slider settings each. Leaving without an Apply that Pod confirmed puts the volume back if it was turned up; it is never raised.
- **The sliders** are HiBy's MSEB's: ten, each -40 to 40 in whole steps of a fixed dB (`SLIDER` in `dsp.c`), the values read from Compás and SonixOS (GPLv3). Its dynamics and spatial controls are out of scope, as Pod's EQ is filters only, and so is its automatic volume, which lets big boosts clip. With a calibration that is at most 21 filters (`BANDS_MAX` is 24, Pod takes 30).
- **Training's words keep their own filters**, those of the eight sliders Attune had, so scores stay comparable.
- **Attune's eight sliders aren't converted.** `old_sliders.c` saves each profile's old sound, calibration included, to `EQ/Ear Lab old - <name>.txt`, and starts the new sliders at 0. The list says so until Sliders is opened. `tuning.txt` stays in the profile's folder.
- **Profiles** are folders in `profiles/`, one per IEM. Opening the list makes a Default when there is none; the main page alone doesn't.
- **Apply** saves the EQ it replaces to `EQ/before_ear_lab.txt`, or `before_ear_lab 2.txt` and so on when that holds another EQ, unless it is one Ear Lab applied: `applied.txt` records each before it is sent, so an answer that comes after the run has left can't cost the user's copy.
- **Import from Attune** (`import.c`): at the server's start and before the list is shown, as long as there is no `profiles/`. It copies and never moves, and gathers the profiles in a folder it renames last, so a power cut leaves none or all. If the card can't take them, the list says so and makes no Default, which would keep them out for good.

## Results

- **Per run:** the mode, the material, the threshold reached and the percentage correct at it. For example: "Peaks, octave bands: threshold +3.5 dB (70.7%)".
- **Per band:** which bands are hardest for you, after enough trials (8 of a band or word), ranked by the share right.
- **History:** progress over time per mode, shown as a simple chart.
- **Where:** Training's Results row lists each level run, with its last and best; a level opens its Progress chart (a silent full-screen run, the music playing on), its Best, its Bands (or Words), hardest first, and its latest ten runs.
- **Read back from the trials:** a run's threshold isn't stored. Its answers are replayed through its mode's staircase, which gives the run's own threshold, so `history.csv` stays the one record. Runs of Spot and fix the EQ change show the share of the error removed. The file is read a character at a time, so any size works (half a megabyte reads in 36 ms under qemu), and only again when it changed.
- **Storage:** `/mnt/mmc/.ear-lab/history.csv`, one row per trial (run, time, mode, level, band, gain, Q, answer, correct, material; for Name the change, band and answer are words), so a user can analyse it on a computer. `run` is the run's start time, which groups a run's trials. Quoted as RFC 4180 CSV.
- **No grades or trophies.** Harman's level scale ("level 8 = trained" in How to Listen) is not reproduced or claimed. Ear Lab's own levels are its own.

## Stack and testing

- **Language:** follow q2-attune's stack. The device target and soft- or hard-float are as Attune settled them.
- **License:** GPL-3.0, as Attune's, since its code is copied in.
- **Host tests:**
  - filter coefficients and responses, against RBJ;
  - the BS.1770 loudness, against the standard's test signals or published reference values;
  - the staircase's convergence, on a simulated listener with a known threshold;
  - the band-energy check, on synthetic signals;
  - the Spot and fix the EQ change scoring;
  - the history CSV.
- **On the device:** develop in WSL with the repos in the Linux filesystem. Install by copying `.ear-lab/` to the card. Read `/mnt/mmc/.ear-lab/ear-lab.log`, which logs start, caps, decode results, skips and errors, capped in size. Test on the release-firmware Q2: card apps don't need dev firmware.
- **Timing:** confirm on the device that A/B switching is click-free, and that decoding plus two filter paths never underruns. Log any ALSA underruns.

## Phases

0. **Investigate (no code).**
   - Read the Pod docs above and q2-attune's code.
   - Confirm `audio=2` screen runs: pausing the player, the `.audio` take and its answer, the volume file, giving the sound back.
   - Confirm the decoders in Pod's FFmpeg libraries under qemu; ask the user to check on the device only if that leaves a doubt.
   - List the files to copy from Attune.
   - Report back: anything this plan gets wrong.
1. **Skeleton and audio.** `q2app`, `run`, the main page, the log, a full-screen run that plays a looped excerpt from the library with instant, loudness-matched A/B on Play/Pause. Done when switching is seamless and equally loud on the Q2.
   - The run is the page's **A/B check** row (`listen`). The wheel picks a test EQ: first *No change (B = A)*, so any click at the switch is heard alone, then peaks, a dip and shelves. The match's gains are on screen, and every decode, match, skip, underrun and clip is in the log with its time.
2. **Peaks (modes 1 and 2).** The staircase, the answer UI, feedback, the band-energy check, and per-run results. Done when a run gives a stable threshold, with two runs in a row landing within one step.
3. **Dips and Name the change (modes 3 and 4).** Ear Lab's word table.
4. **Spot and fix the EQ change and Hear a graph (modes 5 and 6).**
5. **Results and polish.** History and its chart, the per-band breakdown, the About page with the research list, theme colours from `Q2_POPUP`, an icon, the break reminder, handling for missing caps and full cards.
   - The icon: `pane.png` only, a white peak on clear, for Home's Shortcut pane (Split shows it; without it, the Games icon). Library → Apps rows show no icon, so `icon.png` would never be seen.
   - A full card: a trial the history can't save says so on the screen, and in the log.
6. **First use and help.** What a first-time listener needs, on the Q2 itself.
   - **Getting started:** four short pages (A and B, answering, your score, volume) shown once, before the first run of any kind.
   - **Each mode's page:** a few lines on what changes and what to listen for, shown the first time that mode is opened (Find the peak's levels share one page, as do Find the dip's and Name the change's).
   - Both stay on the page's **How it works** list, each a screen. What has been shown is kept in `.ear-lab/seen.txt`.
   - **Listening guidance:** a comfortable level, like everyday listening, kept the same each time; Pod's EQ is off during a run. On Getting started's volume page and an About row.
   - **Plainer run screens:** "Progress 3 of 8" for the reversals, and the result as "You heard changes down to 4.5 dB".
   - No excerpt is loaded ahead of time: a run loads one when it starts, and "Loading…" covers it.
7. **No-change trials.** To catch guessing, as listening tests do.
   - In Peak or dip?, Find the peak, Find the dip and Name the change, about one trial in 8 (`CATCH_EVERY`) leaves B the same as A: never the first trial, never two in a row.
   - **No change** is an answer on every trial, a wide button under the others, so it never gives a no-change trial away. On a real trial it counts as wrong.
   - A no-change trial doesn't move the staircase or count toward Progress. It goes in the history with the band `none` and gain 0, and Results skips it when it replays a run.
   - The result screen shows "No-change trials: spotted 3 of 4", and a tip when fewer than half were spotted.
8. **Release.** A GitHub release zip that packs `.ear-lab/q2-ear-lab` and its files, with a version tag on every release (never `latest`), plus a README with the research basis. Listing it in Pod's `sources.list` and `docs/apps.md` is a pull request the user opens themselves.

## Open questions

- Should the band-energy threshold be 20 dB below average, or lower? Decide by testing in phase 2.
- Should third-octave resolution be offered across all bands, or only within a chosen region? Decide after phase 2.
