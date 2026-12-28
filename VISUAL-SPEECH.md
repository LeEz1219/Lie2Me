# English captions from visible speech

Lie2Me runs an English visual speech recognizer locally on RGB frames. It has no access to the microphone or soundtrack. The result is a hypothesis about spoken English. Translation into English is available on the separate audio track only.

Use one consenting speaker facing the camera, with an unobstructed mouth, even lighting and a stable 25–30 fps source. Frame the face closely enough to see individual lip shapes. A wide full-body view may help with posture measurements while leaving too few pixels for lip reading.

## Included model and offline checks

The [quantized Auto-AVSR model card](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx) limits the visual model to non-commercial research. The development folder includes the encoder, attention decoder, token table, face detector and template. Use **Model setup** to switch English lip reading on or off, check for updates or repair its files. The optional developer checks below run locally.

```bash
./setup.sh --check
./build/test_lips "${LIE2ME_MODELS:-models}"
```

These checks work offline after a test build. The visual test covers frame timing, rotation, exhaustive CTC prefix checks, joint decoding, motion rejection, a neutral two-second ONNX input, the real face detector and both worker threads. The executable can also run its model-independent subset without a directory argument. Passing these tests confirms that the components work together. To measure accuracy, use a muted English speech recording and an independently verified transcript.

```bash
./bin/benchmark muted.mp4 --reference-file verified.txt --expect lips
./bin/benchmark muted.mp4 --reference-file verified.txt --expect lips --paced --no-repair
./bin/benchmark quiet.mp4 --silence --expect lips
```

The first run measures unpaced analysis. The second plays the file at normal speed without a recovery pass. Compare word error rate, dropped frames, coverage and delay. The third checks for false captions on a recording without speech. A successful exit for a speech sample only means the requested track produced words. A high error rate can still make the result unusable.

## Live and final captions

The first draft is requested after roughly 1.8 seconds of usable video. Additional requests are spaced 2.6 seconds apart while the phrase continues. On files with a known end time, the worker uses the latest received frame to reserve the last 650 ms for final decoding once the first draft has been requested. A stop suppresses new drafts as the worker finishes processing queued video. Streams with no known duration keep the normal schedule. A final result supersedes a waiting draft from the same phrase. The live view can revise or withdraw it. Alignment lookahead, queued work and model inference add delay. The unpaced `--fast` path produces final captions only.

After 3.5 seconds a sustained pause in measured mouth motion can end a phrase. Continuous speech normally splits at eight seconds. In lips-only mode, the worker checks the preceding 1.5 seconds for a quieter place to split. It measures sustained movement in the center of the mouth patch, compensating for changes in brightness and one pixel of jitter. Missing detections and long gaps cannot count as pauses. If no suitable pause appears, it keeps the eight-second boundary. The worker keeps one second of lookahead before committing a split so a short final fragment stays attached to the preceding phrase. At stop, remaining material is processed before the report is completed. Each side of an internal split supplies up to 0.48 seconds of extra encoder context. Only scores within the assigned interval produce text. Words near a split can still be missing or repeated.

### Joint visual decoding

The existing visual encoder exposes its normalized 768-dimensional features and 5,049 CTC token scores in one forward pass. ONNX Runtime exposes the additional output in memory. The verified encoder file stays unchanged. The bundled encoder returns one row per input frame, so Lie2Me can reuse its output buffers across drafts and phrases. Updated encoders can report their own output lengths. After each pass the app asks ONNX Runtime to release unused temporary memory.

A six-layer visual Transformer attends to these features using the preceding tokens. The C++ beam search combines the attention and CTC log scores with weights of 0.75 and 0.25. It keeps at most three hypotheses for a draft and eight for a final caption. Both stages run locally with the same vocabulary and no external language service.

CTC prefix scoring accounts for repeated symbols and blank separation. Completed sentences use the exact CTC sequence score. The search prunes weaker hypotheses and stops when no surviving prefix can beat the best completed sentence. A blank greedy result stays blank. The attention model can still favor a linguistically plausible but incorrect word. Uppercase English is common.

For a lower-cost greedy-only session, set `LIE2ME_LIP_BEAM=1` before launch. Widths 2 through 16 set the maximum number of hypotheses for joint final decoding. Model verification and the comparison tool always load the default joint decoder.

## Capture and alignment

The lip reader has a bounded input queue for RGB frames at capture resolution. It uses no intermediate thumbnail or JPEG. The queue holds at most 18 frames or 32 MiB. Paced input can drop frames under load. Unpaced processing waits for room. Individual frames larger than the byte limit are skipped. The session report distinguishes lip queue overflow episodes from lost frames and lists skipped intervals with reasons.

When available, the face mesh supplies the eye centers, nose tip and mouth center. The worker waits up to 240 ms for live annotations. During unpaced processing it waits for the tracker to return a result for each frame. Tracking failures supply an explicit missing result, and stopping the stream releases the wait. Missing alignments fall back to a short-range [MediaPipe BlazeFace detector](https://ai.google.dev/edge/mediapipe/solutions/vision/face_detector). This also supports lips-only sessions. A known multiple-person detection or disagreement between face and pose separates usable intervals even with sparse coverage. A late conflict can withdraw previously displayed text. A visual caption with too few face annotations carries the `limited_tracking` flag and can trigger file recovery. Face reacquisition and a hand near the mouth also break the interval. Three closely spaced consecutive head-turn observations separate a sustained profile from neighboring frontal speech. Some conflicts may go undetected. Lip reading skips frames with the head turned more than 30° from the camera. Expression and movement readings continue up to 40°.

Reliable mesh tracking needs only two frames of lookahead and about 80 ms of nearby shape information per side at 25 fps. The independent detector and missing landmarks retain up to six frames of lookahead and about 240 ms of smoothing per side. Both paths preserve instantaneous translation and interpolate brief gaps only between nearby detections. The C++ worker fits a rotation, translation and uniform scale to four locations from the [Auto-AVSR alignment template](https://huggingface.co/spaces/mpc001/auto_avsr/blob/main/pipelines/detectors/mediapipe/20words_mean_face.npy). It samples an 88 × 88 mouth patch directly from the original pixels using grayscale conversion and bilinear interpolation. The least-squares similarity fit and direct sampling can differ from the [reference preprocessing](https://github.com/mpc001/auto_avsr/blob/main/preparation/detectors/mediapipe/video_process.py), which uses a robust OpenCV fit and a larger intermediate warp.

The worker retains timestamped mouth patches in memory. It checks native timing before resampling to 25 fps by nearest neighbor. Pixel values are divided by 255, shifted by −0.421 and divided by 0.165. The ONNX Runtime CPU encoder receives a tensor of shape `[1, 1, frames, 88, 88]`.

## Missing and incorrect captions

The app separates input gaps longer than 320 ms and excludes windows below 9.9 native frames per second, with fewer than ten source frames or fewer than 18 resampled frames. Low face coverage, a small or abruptly shifting face, weak contrast and negligible movement can also prevent captions. When tracking covers at least 30% of an interval and at least five frames, the worker checks the usable mouth fraction and available motion scores. The image-based motion test subtracts each frame's mean brightness to reduce sensitivity to exposure changes.

These are engineering heuristics. Upsampling cannot recover missing motion. Camera movement, chewing, yawning and lighting changes can still produce false captions. Subtle speech can be missed, and sounds such as *pat*, *bat* and *mat* can look alike. Verify names, negations and numbers against the original source. Audio and visual captions are independent hypotheses. A discrepancy cannot establish dishonesty.

## Optional decoder comparison

With a local labeled LRS3 test shard and the native DuckDB CLI on `PATH`, run the following command.

```bash
./bin/compare_decoders --crops test.parquet --limit 100
```

Each row needs a nonempty `label` and a `video` list of 1–500 prealigned 96 × 96 grayscale frames. The tool uses the center 88 × 88 pixels of each frame. It compares greedy CTC, width-four CTC and width-eight joint search on the same ONNX output. Use `--offset N` to start at row N, counting from zero. The reported edits are aggregate word substitutions, insertions and deletions. This isolates decoding and bypasses face detection, alignment, rejection and live scheduling. The optional `--audio` diagnostic uses four synthetic English sentences and requires FFmpeg with the flite filter. Neither diagnostic opens capture devices or downloads a dataset.

## Attribution and reproducibility

| Asset | Source and revision |
| --- | --- |
| Visual encoder and vocabulary | [eschmechel’s int8 export](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx/commit/9359b251b8d9b8e2d63bada99013bb92eee3b087), derived from Ma et al., [Auto-AVSR](https://github.com/mpc001/auto_avsr), ICASSP 2023 |
| Attention decoder | [LRS3_V_WER19.1](https://huggingface.co/Amanvir/LRS3_V_WER19.1/tree/c0b413f56b164565865a63f00774ee55a9738cc5), converted by [Lie2Me](src/attention_weights.cpp) with per-row INT8 scaling |
| Face geometry reference | [mpc001’s Auto-AVSR repository](https://huggingface.co/spaces/mpc001/auto_avsr/commit/09481f3879d2c73a05cadc3ccf9b387dc44d6bff), 68-point mean face |
| Face detector | [Google MediaPipe BlazeFace Short Range](https://huggingface.co/litert-community/MediaPipe-FaceDetector-BlazeFace-Short-Range), float16, version 1 |

Pinned download URLs and SHA-256 values appear in `models.tsv`. The visual reader verifies all five assets again in `src/lips.cpp` when it loads.
