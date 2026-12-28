# Lie2Me · historical accuracy and performance

These measurements predate the Lie2Me v0.1.0 naming change. The tables retain the original build numbers.

**Ubuntu development build · 19 December 2026 UTC**

The main change is a second decoding stage for English lip reading. It uses the same visual features as the original model, so each phrase needs one encoder pass. In these comparisons, word errors fell by **15.0% on 1,081 prealigned clips** and **30.1% on 154 full videos**. A few clips got worse and three videos produced no text. The two tests measure different parts of the app and should be read separately.

## English lip reading

All accuracy tests used pictures alone. The original C++ 0.3.0 reader used width-four CTC search. The new reader combines CTC timing with a six-layer visual attention decoder. It keeps up to three candidates for a live draft and eight for the final text. The encoder, vocabulary, template and face detector are unchanged. Both the [encoder](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx) and the additional [decoder weights](https://huggingface.co/Amanvir/LRS3_V_WER19.1) run locally. The encoder publisher limits use to non-commercial research.

**Word error rate** is total insertions, deletions and substitutions divided by total reference words. Lower is better. A missing caption counts as deletion of every expected word. The scorer applies Unicode normalization and case folding, ignores apostrophes and separates words at punctuation. It keeps digits distinct from number words. Exact matches use the same normalization.

| Test | Clips | Words | Errors in 0.3.0 → 0.4.0 | Word error rate | Exact matches |
| --- | ---: | ---: | ---: | ---: | ---: |
| LRS3 prealigned mouth crops | 1,081 | 7,955 | 2,478 → 2,106 | 31.15% → 26.47% | 273 → 406 |
| CREMA-D full videos, neutral delivery | 94 | 523 | 60 → 39 | 11.47% → 7.46% | 55 → 68 |
| CREMA-D full videos, expressive delivery | 60 | 335 | 93 → 68 | 27.76% → 20.30% | 19 → 30 |
| **All CREMA-D full videos** | **154** | **858** | **153 → 107** | **17.83% → 12.47%** | **74 → 98** |

### Decoder comparison

The [LRS3 test crops](https://huggingface.co/datasets/mattymchen/lrs3-test) contain 1,321 clips in two Parquet files. The first 240 clips of the first file were used for development. The test above uses the remaining 421 clips and all 660 clips of the second file, totaling 60,966 frames. Both decoders received the same scores on the center 88 × 88 pixels of the 96 × 96 grayscale crops. The native comparison command reproduced the scores on both files.

* On 335 clips the new decoder made fewer errors, on 133 it made more and on 613 it tied. Greedy decoding alone made 2,490 word errors.
* The reduction was 4.68 percentage points. A paired bootstrap over clips gave a 95% interval of 3.81 to 5.56 points. These clips were held out of local tuning. We did not verify speaker separation or the original model training history.
* This test bypasses face tracking, crop alignment, video quality rejection and live scheduling.

### Full video comparison

[CREMA-D](https://github.com/CheyneyComputerScience/CREMA-D/tree/1658cd342dff90010aa843eaeebd53610a08b1dc) contains short acted statements. The tests used the original videos and the published English prompts. Each clip went through decoding, face and pose tracking, mouth alignment, quality checks and captioning in a fresh app process. The soundtrack was disabled with `--fast --video-only`.

* Speakers 1001–1004 supplied 47 neutral development clips, excluded from the table. Speakers 1005–1012 supplied the 94 neutral evaluation clips. Speakers 1013–1024 supplied 60 additional clips, one per speaker for each of five expressive deliveries. Each of the 12 prompts appears once per expressive delivery.
* Across 20 evaluation speakers, 15 had fewer errors, two had more and three tied. Of 154 clips, 39 improved, 10 regressed and 105 tied. The reduction was 5.36 percentage points. A paired bootstrap over speakers gave a 95% interval of 3.23 to 7.99 points. Both bootstrap estimates use 10,000 resamples with replacement and reflect only the samples tested.
* The prior app returned words on all 154 clips. The new app returned words on 151. The three abstentions were all expressive clips. They are included in the error counts. Short, repeated prompts, front-facing speakers and controlled recording conditions limit how well the results predict everyday speech.
* Both versions processed all 12,598 frames without queue losses, with 12,594 frames accepted by the lip tracker. The movement summaries, per-second timelines and 92 detected movement events were identical across versions on these files. This checks consistency. No ground-truth body or facial event annotations were used.

### Longer recordings

For each of the eight neutral speakers, the same short clips were joined in filename order and re-encoded as lossless video. These eight files reuse the 523 reference words above and are excluded from all other totals. Each version received the same 7,788 frames and the same timing gap in one file. These sequences test phrase boundaries across multiple statements. They do not represent spontaneous conversation.

With the independent face detector and `--fast --video-only --no-pose-face`, errors fell from 55 to 38, or 10.52% to 7.27%. The stronger decoder with fixed time splits made 48 errors. The final version checks for a sustained pause in the 1.5 seconds before a forced split and uses existing lookahead to position the boundary.

Before the final queue adjustment, the same files played at their original speed with face and pose tracking enabled and repair disabled. A second analysis was running during the last six pairs. On the first pass, final lip captions had 65 word errors in 0.3.0 (12.43%) and 46 in the 0.4.0 candidate (8.80%). The median time to the first draft moved from 3.11 to 2.09 seconds on the playback clock. That 0.4.0 candidate processed 7,775 of 7,788 input frames. The previous version missed five tracking frames and the candidate missed 13. Neither lost frames from the lip queue. The 64 timing runs below used the final executable with no other Lie2Me jobs running. In a separate isolated repeat of the first file (speaker 1005), the final app processed 1,075 of 1,075 frames and made 13 word errors in 67 words. This spot check is excluded from the eight-file comparison.

I also tested using pixel motion to adjust the forced split when face tracking was enabled. On the same eight joined files with unpaced tracking it reduced errors from 46 to 40. On eight additional speakers (1025–1032, 96 neutral videos joined by speaker, 536 words) it raised errors from 40 to 42. Two additional speakers improved, two regressed and four tied. Face tracking therefore keeps its existing pause logic. The pixel search is used only with the independent face detector.

## Processor and memory measurements

The trials ran on this computer with Ubuntu 26.04.1 LTS, an Intel Core i9-13900H and 20 available logical CPUs. Both builds used CPU inference, the same existing model files, four OpenMP threads by default and one OpenBLAS thread. The new build also loads its 62.8 MiB INT8 attention decoder.

Each number below is a median over four runs per version, alternating which version ran first. Every run launched a fresh command-line process. Wall time includes model loading, decoding and saving JSON. CPU time adds user and system seconds across threads, so higher CPU time can accompany a shorter wait. Peak resident memory comes from GNU time and is shown in MiB. Other Lie2Me test jobs were kept out of these timing runs. The laptop was also running its normal desktop. The measurements describe this machine and these workloads.

### Offline processing

Each entry shows 0.3.0 → 0.4.0. The five workloads used unpaced file analysis with final captions only.

| Workload | Wall seconds | CPU seconds | Peak MiB |
| --- | ---: | ---: | ---: |
| Audio, vision and lips | 5.07 → 3.93 | 11.72 → 14.34 | 867 → 846 |
| Face and body only | 4.06 → 2.97 | 7.07 → 8.20 | 253 → 282 |
| Lips with independent detector | 1.81 → 1.85 | 4.23 → 5.09 | 660 → 620 |
| Vision and lips | 6.91 → 5.17 | 13.20 → 16.36 | 940 → 827 |
| English audio only | 0.80 → 0.78 | 2.38 → 2.34 | 387 → 387 |

### Original-speed playback

File playback used the input timestamps and disabled automatic repair. Wall time includes playback. The finish column measures the time spent draining work at the end. The last column compares the median number of frames with a fresh pose in each build, followed by the number of input frames.

| Workload | Wall seconds | CPU seconds | Peak MiB | Finish seconds | Fresh pose frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Speech video, 480 × 360 | 10.34 → 10.37 | 15.06 → 16.30 | 948 → 724 | 0.39 → 0.33 | 268.5 → 264.0 of 281 |
| Mixed tracks, 256 × 256 | 8.84 → 8.80 | 14.20 → 16.10 | 954 → 842 | 0.13 → 0.17 | 171.0 → 169.0 of 178 |
| HD mixed tracks, 1280 × 720 | 10.79 → 10.72 | 23.95 → 24.91 | 1232 → 1023 | 0.54 → 0.57 | 227.5 → 238.5 of 281 |

The first visual draft on the 480 × 360 recording was ready at 2.98 seconds in the previous build and 2.04 seconds in the new build. On the HD workload the corresponding times were 3.00 and 2.02 seconds. These are median media-clock timestamps measured inside the app. Model startup and the delay until the next screen refresh are excluded.

The new build processed 2,960 of 2,960 input frames over 12 playback trials. No video frames, lip frames or audio blocks were lost to queue overflow.

Combined offline processing used 22.5% less elapsed time and 22.4% more CPU time. Processing face and body measurements with lip reading took 25.2% less elapsed time. Independent lip reading took about 0.04 seconds longer and audio alone about 0.02 seconds less. The parallel pose graphs added about 29 MiB to the face-and-body-only workload. Small differences can vary with background work and CPU frequency.

During HD playback, peak memory fell 16.9% while elapsed time stayed about the same. The number of fresh pose readings varied with workload. The 256 × 256 mixed playback produced two different final lip transcripts in four trials of each version. Other timing inputs had consistent final text within each version. A separate scheduling comparison with an earlier 0.4.0 candidate removed a late draft in all four short speech trials while keeping the same final words and intervals.

### Timing inputs

* `combo.mkv` pairs the 178-frame [TorchAudio visual example](https://download.pytorch.org/torchaudio/doc-assets/avsr/original.gif) at 25 fps with an unrelated synthetic English voice. `phrase.wav` is the same 7.945-second, 16 kHz mono recording. These are workload tests only.
* `talking.mkv` contains 281 frames at 30 fps. It joins four neutral development clips from speaker 1001 in the order DFA, IOM, TAI and MTI. The video uses lossless FFV1 compression. The spoken reference has 22 words.
* `hd.mp4` uses the same 281 frames scaled to 960 × 720, padded to 1280 × 720, encoded as H.264 and paired with unrelated synthetic AAC audio. This measures HD processing cost. Upscaling adds no new visual detail.

### Implementation notes

The app retains a single chronological face tracker. For unpaced video at 20 fps or above with at least four logical CPUs available, two independent pose trackers process alternating frames. Results are combined in time order. Playback and camera input keep one adaptive pose tracker. Under load it can reuse a recent pose to preserve face and lip processing. Coverage and scores can vary with the motion and the hardware.

Audio and visual models can load in parallel. The media reader reuses a bounded number of RGB buffers after all consumers release them. Accurate face landmarks allow shorter alignment lookahead. A later lip draft can be skipped near a file's end, including any video already in the queue. Hidden tabs skip preview encoding. The desktop receives changed captions and events incrementally and the completed report remains self-contained.

The lip reader reuses output buffers for the bundled encoder and asks ONNX Runtime to return unused temporary memory after each pass. On glibc, Lie2Me limits the number of allocator arenas in its own process when no user arena settings are present. It releases unused pages after loading the visual model and at desktop session teardown. A separate native test processed the combined file three times in one process with preview enabled. After each session, resident memory was approximately 132, 181 and 156 MiB. This test covers the analysis engine and excludes the browser's own processes.

## Verification and reproduction

The Ubuntu folder contains the native developer tools. Normal desktop use needs no dataset or terminal. The following optional commands expect local test data and a native DuckDB CLI for the Parquet comparison.

```bash
./verify.sh --desktop
./bin/compare_decoders --crops train-00000-of-00002-6d235766a16b101a.parquet --offset 240 --limit 421
./bin/compare_decoders --crops train-00001-of-00002-a89b175a3b0aa629.parquet --offset 0 --limit 660
./run.sh --analyze sample.flv --video-only --fast --output result.json
./bin/benchmark result.json --session-report --reference-file reference.txt --expect lips --json
./run.sh --analyze longer.mkv --video-only --no-repair --output playback.json
./bin/benchmark playback.json --session-report --reference-file longer.txt --expect lips --json
```

For the CREMA-D neutral set use all available files for the speaker IDs above with the suffix `_NEU_XX.flv`. To reconstruct the expressive set, order prompts as `DFA IEO IOM ITH ITS IWL IWW MTI TAI TIE TSI WSI` and deliveries as `ANG DIS FEA HAP SAD`. For delivery index *i* starting at zero, choose prompt index `(speaker − 1013 + 2 × i) mod 12`. Use intensity `MD` for IEO and `XX` for all others. The video filenames and evaluation rules were selected before scoring.

* All eight native test groups passed, covering sessions, audio, vision, lip reading, reports, practice data, media and model management. All 13 model files passed their integrity checks. The built-in model manager recovered a missing attention decoder in an isolated test profile and rejected a truncated repair.
* Three negative controls ran both with face tracking and with the independent lip detector. A held face frame (90 frames), two simultaneous faces (61 frames) and a generated pattern without a face (400 frames) produced zero captions in six runs. Other kinds of motion can still trigger false captions.
* Under a four-logical-CPU affinity limit the app used the single-pose path and processed 281 of 281 frames, matching a 22-word development prompt sequence. The export contained HTML, JSON, CSV and a visual SRT, with owner-only permissions.
* Hidden GTK and WebKit tests exercised live drafts, final captions, the summary, movable cards, stale readings, scripted matching, reset and suspending previews on other tabs. At widths of 840, 1,024 and 1,280 pixels, both tested percentile labels fit their cards. An extended 18.7-second playback check reached the test harness's 60-second limit while automatically replaying video during sustained CPU contention. The same check passed in isolation. The tests used local files and synthetic practice labels. No physical webcam or microphone was accessed for these measurements.

### Short tracking stalls

For camera input and normal playback, the tracking queue has three slots and can temporarily use up to two more when the queued video spans at most 140 ms. This gives the tracker time to catch up before a missed frame causes the app to replay a file. Unpaced file analysis still waits for a free slot.

A stress test paused the tracker four times in the 281-frame recording. Two instrumented runs per setting used eight logical CPUs while a second job ran on other CPUs. These timings are separate from the main benchmarks.

* With 120 ms pauses the three-slot version missed two or three frames and replayed the file both times. The new rule kept all 281 frames on the first pass, reducing median elapsed time from 17.89 to 11.04 seconds. The final captions and their timestamps matched.
* With 300 ms pauses both versions needed recovery. The larger buffer missed slightly fewer frames, but 22–24 tracking results passed the lip reader's 240 ms deadline, compared with 16 before. All runs recovered the complete recording. A camera stream has no replay.
* In 12 additional trials without injected delays, both policies processed every frame. Those runs used four, six or eight logical CPUs and never needed more than two waiting frames.

### Slow offline tracking

Under heavy load, a preliminary version used face annotations for only 91 of 97 frames in one clip even though tracking completed. An instrumented test added a 2.275-second delay before the first tracking pass on that file and reproduced the loss. Unpaced analysis now waits for each tracking result, including an explicit missing result on failure. The delayed test then used 97 of 97 annotations. Both runs decoded the same words. Live input keeps its 240 ms wait limit.

The final executable repeated all 154 full videos after the scheduling changes. The caption text and intervals, movement summaries, per-second timelines and detected events all matched the earlier 0.4.0 results. The one change in annotation coverage was the 97-frame clip described above. Rescoring all 308 reports from the old and new builds reproduced the error counts in the table. For a shutdown test, interrupting unpaced processing on four and twelve logical CPUs produced complete partial reports for all 105 and 182 frames received, respectively.

### File recovery under CPU pressure

A separate HD playback run limited the process to two logical CPUs with recovery enabled. The first pass processed 278 of 281 video frames. Automatic replay restored all three missing frames and preserved the first-pass diagnostics. The first pass and replay each made two errors across 22 reference words. The scoring uses completed first-pass captions from `caption_history` and the recovered `captions`. The two short previews in `live_captions` were excluded. The run took 21.79 seconds, including 11.65 seconds for final processing and replay. This recovery requires a local recording.

## What the meter measures

**Baseline change** ranks current movement or pitch changes against 50 samples of earlier behavior from up to a minute. **Scripted lie match** compares the last eight seconds with the participant’s own scripted answers, relative to the rest of the session. The two readings have different meanings. Neither is a probability that someone is lying.

v0.1.2 compared changes with a fixed ten-second reference. The next version let that reference grow to a minute. On neutral read speech from 13 held-out speakers, using pitch alone, readings at or above the 80th percentile fell from 27% to 9% of the time and at or above the 95th from 9% to 2%. The cost was sensitivity. After an artificial 25% pitch rise, readings reached the 80th percentile 53% of the time instead of 63%.

### Pitch, brief losses and cue weights

The current meter was then compared with that version on recorded measurements of both sound and picture. The footage is 56 minutes from the 121 clips of the [Real-life Trial dataset](https://doi.org/10.1145/2818346.2820758). The read speech comes from 40 speakers of [LibriSpeech](https://www.openslr.org/12) test-clean. The footage and another 40 speakers guided the settings. The read speech below was measured once, after everything was fixed. A known change was added to the recorded cues, and the area under the ROC curve (AUC) shows how well the reading separates changed from unchanged windows. 0.5 is chance. Each interval comes from resampling whole speakers.

| Measure | Previous | Current | Difference, 95% interval |
| --- | ---: | ---: | --- |
| Footage, share of time with a reading | 50% | 59% | |
| Footage, unchanged readings at 80 or above | 23.7% | 13.4% | |
| Footage, pitch raised 3 semitones, AUC | 0.515 | 0.676 | +0.115 to +0.190 |
| Footage, lip press raised 0.1, AUC | 0.661 | 0.718 | +0.023 to +0.118 |
| Footage, pitch raised 1.5 semitones with lip press, AUC | 0.665 | 0.763 | +0.069 to +0.130 |
| Footage, brows, head and hands raised 0.15, AUC | 0.884 | 0.778 | −0.137 to −0.037 |
| Read speech, share of time with a reading | 35% | 74% | |
| Read speech, unchanged readings at 80 or above | 8.2% | 6.4% | |
| Read speech, pitch raised 1.5 semitones, AUC | 0.596 | 0.667 | +0.040 to +0.107 |
| Read speech, pitch raised 3 semitones, AUC | 0.748 | 0.846 | +0.063 to +0.133 |
| Read speech, pitch lowered 3 semitones, AUC | 0.806 | 0.752 | −0.094 to −0.020 |

The lower response to brows, head, hands and falling pitch is intended. The published averages for those movements are close to zero, and pitch tends to rise rather than fall. In the footage, 81% of face losses lasted half a second or less, and each one used to erase the calibration.

### Voice, face and body together

The meter then gained two cues, chin raise and facial expression, a margin that grows with the total cue weight, and facial readings up to 40° from the camera instead of 30°. The comparison below is with the version in the table above.

The 121 clips were divided by trial before any result was seen, so nobody appears on both sides. 72 clips from 16 trials guided the settings. The other 49 clips from 16 trials were measured once, after everything was fixed. The version in the table above had been set on all of the clips. The combined changes shift several cues at once. The published pattern shifts each cue by five times its [published effect](https://doi.org/10.1037/0033-2909.129.1.74), in units of the person's own variation. It shows how the dial responds if those effects are right, and it favors a meter that includes the new cues. Intervals come from resampling whole trials.

| Measure, 49 held-out clips | Previous | Current | Difference, 95% interval |
| --- | ---: | ---: | --- |
| Voice, face and body shifted together, AUC | 0.652 | 0.850 | +0.151 to +0.290 |
| Body cues, AUC | 0.612 | 0.814 | +0.114 to +0.328 |
| Face cues, AUC | 0.716 | 0.788 | +0.026 to +0.121 |
| Published pattern, AUC | 0.637 | 0.739 | +0.038 to +0.152 |
| Lip press raised 0.1, AUC | 0.776 | 0.779 | −0.028 to +0.040 |
| Pitch raised 3 semitones, AUC | 0.704 | 0.672 | −0.086 to +0.025 |
| Head turn alone, AUC (0.5 is best) | 0.662 | 0.573 | −0.130 to −0.047 |
| Unchanged readings at 80 or above | 11.2% | 11.6% | −4.0 to +8.4 points |
| Share of time with a reading | 35% | 35% | |

**False alarms did not improve.** On the clips that guided the settings they fell from 13.8% to 8.7%, but the held-out clips show no difference. A larger margin of 0.10 lowered them further on the first set. It also hid two thirds of the pitch rises that used to reach the 80th percentile, so it was rejected.

Facial readings were available in 66% of all frames instead of 52%, and blinks could be seen in 36% instead of 26%. Most of the gain comes from one trial filmed from the side. In the held-out clips facial readings rose from 60% to 64%. From 30° to 40° the coefficients were as steady as from 20° to 30°, and readings from the left and right eye still agreed (r = 0.86 to 0.91). Beyond 40° that agreement fell to 0.53.

With sound alone little changed. On 33 speakers of LibriSpeech test-other, not used before, a rise of 3 semitones gave an AUC of 0.791 instead of 0.785, and unchanged readings reached 80 5.4% of the time instead of 5.7%.

The expression cue was checked on 96 posed clips from eight actors of [RAVDESS](https://doi.org/10.5281/zenodo.1188976). Compared with the same actor's neutral face, it ranked sad, angry, fearful and disgusted faces above neutral ones with an AUC of 0.97 for FMAE and 0.92 for MobileFaceNet. Both ranked every happy clip below neutral. Posed faces are easier than spontaneous ones. The footage was measured with MobileFaceNet, because FMAE is too slow on the CPU used here.

### Offline analysis on four CPUs

Two pose trackers now share the frames of a file from four logical CPUs instead of eight. On a four-CPU cloud machine, analyzing a 37-second clip took 33.9 seconds instead of 46.8 with sound, lips and tracking, and 28.9 instead of 43.4 for video alone (two runs each, without FMAE). Three other clips took 20–25% less time. Captions, event counts and mean measurements were the same in all of them, and 200 of 200 frames compared one by one were identical. Clips below 20 fps, live input and playback at normal speed work as before.

### Scripted lie match

In simulated practice profiles, three real differences of 0.8 standard deviations gave an AUC of 0.78 on new sessions after ten sessions of eight answers, compared with 0.57 for the previous five-neighbor vote. The dial appeared for about six in ten of these profiles after 40 answers and for nearly all after 80. With differences as small as the published averages, both versions stayed near 0.5.

A second test ran complete sessions through the app with recorded speech. The false answers were raised by two semitones and each session had a different microphone level. After 48 practice answers in eight sessions, the current version sorted 15 of 20 answers in four new sessions correctly and withheld four. The previous version sorted 9 of 22 correctly and withheld two.

### Real statements

**None of this shows that the app detects lies.** On the 77 clips of real false and true statements with at least three seconds of readings, the average *Baseline change* had an AUC of 0.52. The 95% interval of 0.41 to 0.72 includes chance. The previous version had 0.49.

On 113 usable clips of real false and true statements, a model of the same cues reached an AUC of 0.59 for new speakers. The 95% interval of 0.48 to 0.68 includes chance. A control that saw only the video size, frame rate, bit rate and audio format reached 0.55 on the same clips, and the two cannot be told apart. Tested on other clips of the same speaker, the control reached 0.90 and the cues 0.87. Any apparent success on this footage can come from how it was recorded.
