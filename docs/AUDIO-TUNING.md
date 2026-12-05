# Tuning the microphone enhancement (noise suppression, echo cancellation, AGC)

Status: the DSP in `social/core/media/audioenhance.*` has only been tested with synthetic signals and never listened to. Its constants are first guesses. This is the procedure for
tuning them on real recordings. Nothing here was run when it was written.

## What each stage does (and cannot do)
* **Noise suppression:** an 80 Hz high-pass plus an adaptive-floor downward expander. It lowers steady noise *between* words (fans, hiss, rumble). It does not remove noise while you talk.
* **AGC:** slow level follower, target about -20 dBFS, +12 dB / -6 dB limits, soft limiter. Adapts only while speech is detected.
* **Echo cancellation:** 128 ms NLMS filter at 16 kHz fed with the real speaker signal, double-talk freeze, divergence reset, mild residual suppressor. It cancels the **voice band only** (below about 4-5 kHz) and cannot cope with an echo path longer than 128 ms. It needs seconds of far-end speech to converge. Headphones remain the best fix.
* **Low CPU:** echo cancellation off, Opus complexity 2.

## 1. Record a call
1. On the PC that hears the echo, set the environment variable **`GL_AUDIO_DUMP=C:\gl-audio`** (any folder) and start the chat from that shell. Join a call with another person and talk for at least a minute, including 10 s of the other person talking alone (echo), 10 s of you talking alone, a few seconds of both, and 10 s of silence (background noise).
2. The chat writes `audio-<time>.glad`: reference frames (what went to the speaker), raw microphone frames and the processed frames, in the order the audio worker handled them.
3. **This file contains what you said and heard.** Handle it like a recording. It is only written while the variable is set.

## 2. Replay it
```
audioenhance_tune --list                                            # every tunable and its default
audioenhance_tune call.glad --ns --aec --agc --out processed.wav --mic-out raw.wav
audioenhance_tune call.glad --aec aecStep=0.15 aecGeigel=0.6 --out aec.wav
audioenhance_tune call.glad --check                                  # same stages as the app used: must print "identical"
```
It prints one line per second: input and output level, AGC gain, noise floor, and a rough echo reduction (dB) while the far end talks. Listen to `raw.wav` and `processed.wav` side by side (48 kHz mono, 16 bit).
`--check` (no stages given) only makes sense for a call recorded with the same stages and defaults; it exists to prove the code still produces the recorded samples.

## 3. What to listen for and which knob to turn
| Symptom | Try |
|---|---|
| Echo still audible after 10 s of far-end speech | raise `aecStep` (0.25 -> 0.4); check the echo reduction column; if it stays under 10 dB the path may be longer than 128 ms or non-linear (cheap speakers): nothing in these knobs fixes that |
| Your own voice is cut or "underwater" while the other person talks | lower `aecGeigel` (0.5 -> 0.35, so double talk is detected earlier) and/or raise `aecResidualGain` (0.4 -> 0.6) |
| Echo comes back when you move or change the volume | raise `aecStep`; watch the "converging" tag |
| Word endings chopped | raise `nsHoldBlocks` (50 -> 100) or `nsRelease` is too high: lower it |
| Breathing or keyboard noise between words still audible | lower `nsMinGain` (0.12 -> 0.06), raise `nsThreshold` (2.5 -> 3.5) |
| Speech sounds gated or "pumping" | raise `nsMinGain`, lower `nsThreshold` |
| Hiss rises when you stop talking (AGC) | raise `agcSpeechMin` (0.004 -> 0.008) |
| Quiet speaker still too quiet / loud speaker clipped | `agcTarget`, `agcMaxGain`, `agcDown` |

## 4. Make a result permanent
The tunables are plain fields of `EnhanceTuning` (`audioenhance.h`). Change the defaults there, re-run `audioenhance_test` (the thresholds in it are guesses too: if a limit fails, listen before editing the limit), re-record a call, and run `--check` on a new recording. A user-facing "strength" setting is not implemented.
