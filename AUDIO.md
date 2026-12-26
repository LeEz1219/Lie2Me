# Native audio

Lie2Me transcribes the audio track locally. Use English mode for
English speech. Automatic mode detects the input language for each utterance and
asks multilingual Whisper to translate it into English. The exported language
code identifies the detected input. These captions are independent of visual
lip reading. A voice off camera can still produce audio captions.

## Timing and quality

* The audio worker accepts mono signed 16-bit samples at 16 kHz. Every block
  carries its start time. Differences over 25 ms from the expected time close
  the previous utterance and reset speech detection.
* A 640 ms rolling Silero context tests for speech. Missing or failing Silero
  inference sets the gate warning and switches to a −52 dBFS level threshold.
  Noise can trigger the fallback. Level, clipping and periodicity are acoustic
  measurements. Pitch is reported only for a sufficiently clear periodic peak
  between 65 and 500 Hz. It can follow a musical tone or a harmonic. The Lie
  Meter and Practice lab need speech detection for pitch, so it also runs for
  them when transcription is off.
* Each utterance can retain 400 ms of lead-in. Live drafts start after 3.2 s
  and expand every 3.2 s until finalization. Fast processing skips drafts.
  Half a second of quiet closes a window. Near 12 s of continuous sound, the
  segmenter chooses a low-energy boundary in the last second and preserves
  the remaining samples. End of stream flushes the last voiced window.
* Whisper supplies segment timestamps within the captured window. The decoder
  suppresses empty input, windows with a no-speech score above 0.8 and weak
  sequences below the −1.2 log-score threshold. These heuristics can reject
  very short or quiet speech. Drafts can change or disappear.

## Implementation and checks

On Ubuntu and Windows, Automatic and Discrete GPU try the first visible NVIDIA GPU
that supports FP16 when the driver and cuBLAS 12 are available. Integrated GPU
keeps Whisper on the CPU on these platforms. On Apple M-series Macs, Automatic
and Integrated GPU try Metal Performance Shaders. CPU only bypasses GPU inference
on all platforms. If GPU setup fails, Whisper uses CPU INT8 when supported,
otherwise CPU FP32, with one to four threads. If GPU decoding fails, it retries the
same audio window once on the CPU and stays on the CPU for the rest of the
session. Set `LIE2ME_WHISPER_CPU=1` to force CPU decoding during troubleshooting.

On Ubuntu, Lie2Me tries an optional machine-local copy of cuBLAS in `vendor/local-cuda/` next to the build before the system library. This directory is excluded from Git and release packages. No system library or driver changes are required for the CPU fallback. Session JSON records the last selected backend in `audio_device`.

The C++20 implementation in src/audio.cpp computes a 400-point FFT and Slaney
log-mel features directly. CTranslate2 uses a beam size of 3.
Detection and translation reuse the same encoding.
Silero runs through ONNX Runtime. The runtime uses local files in the whisper
model directory and silero_vad_v6.onnx. It does not send audio to a service.

The standalone test in tests/test_audio.cpp accepts the model directory as its
first argument. It checks tone frequency, clipping, silence, gaps, draft and
final boundaries, fallback and sample preservation. The inference checks exercise
both decoder modes with synthetic English speech. Qt builds decode a
[fixed clip](tests/fixtures/README.md) with FFmpeg. The Ubuntu test generates
the same phrase with the flite filter. The test reports the device used after decoding and checks
the CPU override when set. A separate Spanish smoke test with synthetic speech identified
Spanish correctly but translated “tiempo” as “time” in a weather sentence.
Synthetic checks verify that inference runs. Measure word errors, translation
quality and caption delay on representative recordings before relying on it.

The CTranslate2 headers and license come from the v4.9.4 source release.
The half_float headers retain their included license.
