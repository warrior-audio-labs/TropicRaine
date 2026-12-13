# Tropic Raine

This is Tropic Raine, a plugin for VCV Rack. I made it because I wanted to sequence African and Caribbean melodies for the longest time. When VCV rack became accessible, I decided to make this for myself so I could use it in my own live sets. It is a sequencer that uses African and Caribbean rhythms to create melodies and bass lines in the VCV rack modular environment. It is 100% compatible with rack access and should be 100% usable by blind users using screen readers. It was vibe-coded with AI, open code specifically. I am not a software developer and do not claim to be. For users feel free to download and enjoy this plugin, and for developers if you feel you can make a meaningful contribution or improvement to this plugin, please feel free to submit your contributions for review.

An accessible 1-voice Latin/African/Caribbean-inspired melody sequencer for
VCV Rack, built RackAccess-first in the focused-cell editing pattern: four
pattern banks of sixteen patterns up to 64 steps, scale/root/transpose and
octave-range controls, per-step note, gate, tie, probability, ratchet,
condition, and ghost editing, pattern variation, lock and shift, swing, and
fill — every control a standard Rack widget with a clear spoken name and
real-world values. The melodic sibling of Tropic Step.

## Using Tropic Raine with VoiceOver and RackAccess

Transport and pattern controls come first in tab order: **Clock source**
(Internal/External), **BPM** (30–300, spoken in BPM), **Run**, **Run source**
(Internal/External), **Pattern bank** (Afro-Caribbean, Latin,
African-Caribbean, Custom), **Pattern** (1–16, spoken by pattern name where
the bank provides names), and **Pattern length** (1–64 steps).

**Melody controls:** **Scale** (spoken scale name), **Root note** (C–B),
**Transpose semitones** and **Transpose octaves**, and **Octave range low** /
**Octave range high**, which fold the melody into the chosen octave window.

**Variation and timing:** **Variation mode** (Off, Offset, Multiply,
Offset + Multiply) with **Variation amount** (percent), **Swing** (0–60%,
spoken percent), **Pattern Lock**, **Pattern Shift** with **Pattern Shift
Bars** (spoken in bars), and **Fill CV** (below).

**Focused step editor:** **Edit step number** speaks the step-in-bar and bar.
For the selected step: **Selected step note** (spoken by note name, C1–C6),
**Selected step gate**, **Selected step tie**, **Selected step probability**
(percent), **Selected step ratchet** (1–4), **Selected step condition**
(trigger conditions spoken by name), **Selected step ghost**, and
**Edit bar number**. Within-bar step gate buttons give quick per-step gate
toggles for the current bar.

**Outputs:** **Pitch CV output**, **Gate output**, **Clock output**,
**Reset output**, and **End of pattern output**.

**Inputs:** **Clock input**, **Run input**, **Reset input**, **Pattern bank CV
input**, **Pattern CV input**, **Transpose semitones CV input**,
**Transpose octaves CV input**, **Global probability CV input**,
**Ratchet CV input**, **Variation amount CV input**, **Length CV input**,
**Swing CV input**, **Randomize melody trigger input**,
**Pattern advance (next pattern) trigger input**, and **Fill CV input**.

## Controls reference

| Control | Range | Default | Spoken value |
|---|---|---|---|
| Clock source | Internal / External | Internal | label |
| BPM | 30–300 BPM | 120 BPM | BPM |
| Pattern bank | Afro-Caribbean / Latin / African-Caribbean / Custom | Afro-Caribbean | bank name |
| Pattern | 1–16 | 1 | pattern name/number |
| Pattern length | 1–64 steps | 16 | steps |
| Scale | built-in scales | second scale in list | scale name |
| Root note | C–B | C | note name |
| Transpose semitones / octaves | −12…+12 st / −3…+3 oct | 0 | semitones / octaves |
| Octave range low / high | 1–7 | 3 / 5 | octave numbers |
| Variation mode | Off / Offset / Multiply / Off+Mul | Off | label |
| Swing | 0–60% | 0% | percent |
| Pattern Shift Bars | 1–64 bars | 4 bars | bars |
| Selected step note | C1–C6 | C4 | note name |
| Selected step probability | 0–100% | 100% | percent |
| Selected step ratchet | 1–4 | 1 | count |

## Ports

| Port | Type | Notes |
|---|---|---|
| Clock Input | CV in | external clock when Clock source is External |
| Run Input | CV in | external run transport |
| Reset Input | CV in | resets step position |
| Pattern Bank CV / Pattern CV | CV in | bank and pattern selection |
| Transpose Semitones/Octaves CV | CV in | live transposition |
| Global Probability / Ratchet / Variation Amount / Length / Swing CV | CV in | global modulation |
| Randomize Melody Trigger | CV in | retriggers variation randomisation |
| Pattern Advance Trigger | CV in | advances to the next pattern |
| Fill CV Input | CV in | fill expression |
| Pitch CV Output | CV out | 1V/octave melody pitch |
| Gate / Clock / Reset / End of Pattern Outputs | CV out | gates and transport pulses |

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/TropicRaine-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v2.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence

Tropic Raine is free software under the **GNU General Public License v3.0 or
later** (see the `LICENSE` file). Original implementation; no third-party code
or content is included.
