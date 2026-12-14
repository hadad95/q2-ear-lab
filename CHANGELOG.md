# Changelog

- **Unreleased**:
  - The sound no longer skips up to 21 ms when the output takes only part of a block, or after it recovers from an underrun: the rest of the block is written, and after a recovery the same block again. Thanks to DiamondBond for finding it.
  - Find the peak and Find the dip: the bands are a scroll box. Turn the wheel to go through them; it loops round from No change back to the lowest band.
  - Name the change: in the 4-word and 8-word levels, each word sits next to its opposite (fuller ↔ thinner), from bass to treble. One turn of the wheel moves between them.
  - Spot and fix the EQ change: turn the wheel to choose Frequency, Gain or Check, and press Centre to change the one chosen. You can go back to either in any order, and an extra press of Centre no longer checks before you're done. A fast turn of the wheel moves in bigger steps.
  - Log: a band Peak or dip? skips is named by its frequency.
- **1.0.0**: The first release, for Q2 Pod 2.0.0 or later.
  - Peak or dip?: part of the sound in B is turned up or down; say which.
  - Find the peak and Find the dip: find the range that's turned up or down, from low, mid or high to third octaves. Dips are a mode of their own, as they're much harder to hear.
  - Name the change: pick the word for what changed, such as warmer, brighter, boxy or more air, in four levels.
  - Spot and fix the EQ change: find a hidden peak or dip and undo it with your own EQ, scored on what's left.
  - Hear a graph: hear what EQ curves sound like, against flat. Practice, no score.
  - A/B check: flat against test EQs, to check switching and loudness matching.
  - Difficulty adapts as you answer, and each run gives a score: the smallest change you hear about 7 times in 10. A and B are always matched in loudness, and about one trial in 8 is a no-change trial, to catch guessing.
  - Your own music, chosen from the whole card, a folder or the last song played, or pink noise. Only ranges the music has enough sound in are asked about.
  - Results: each level's last and best score, a progress chart and your hardest bands or words, from `history.csv` on the card.
  - How it works: a short getting-started guide and a page on each mode, each shown by itself the first time.
  - A break reminder after 20 minutes of listening.
