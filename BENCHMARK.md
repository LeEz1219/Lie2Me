# Measure caption accuracy and tracking coverage

Run these commands from the Lie2Me directory after installing the app and its models. The default run decodes local files at native frame times without playback pacing. It includes startup, decoding, inference and final report generation in the elapsed time.

## Prepare a reference

Use a local recording of a consenting English speaker facing the camera. A steady shot with a visible mouth, shoulders and hands allows both caption tracks and the motion measurements to run. Begin with one visible speaker and no background dialogue. Put a verbatim transcript of the entire clip in a UTF-8 text file. Omit names used as speaker labels, timestamps, background noise descriptions and subtitle formatting. Use the same convention for writing numbers in each evaluation.

```bash
./bin/benchmark interview.mp4 --reference-file english.txt --expect both
```

For a video of a speaker mouthing a known English phrase, require only the visual track. To check whether the visual transcript depends on audio, repeat the test after removing the audio track while keeping the same video.

```bash
ffmpeg -n -i interview.mp4 -map 0:v:0 -c:v copy -an muted.mp4
./bin/benchmark muted.mp4 --reference-file english.txt --expect lips
```

Use `--expect audio` for audio-only input. The default sound model translates into English. Add `--english` for a known English source to test English transcription directly. Compare both modes on the same recordings. A bilingual reviewer should check translated captions for omissions, negation, names and quantities because several English phrasings can convey the same meaning.

## Compare live and final output

```bash
./bin/benchmark interview.mp4 --reference-file english.txt --expect both --paced --english
./bin/benchmark interview.mp4 --reference-file english.txt --expect both --paced --english --no-repair
./bin/benchmark report.json --session-report --reference-file english.txt --expect both
```

- `--paced` plays the file at its original speed. The live score uses the last provisional text for each span, or the final text where no preview was produced. It counts each span once. Earlier revisions can differ. Final scores use the completed transcript.
- When playback overload drops work, a visual caption has limited tracking or expression scores arrive too late, the analyzer can run a second pass of the affected track. The `replay` section preserves first-pass counts and the repair status. The main coverage and drop counts describe the final run. Use `--no-repair` to examine the initial pass alone.
- `--session-report` scores an existing desktop or CLI JSON export without running inference. The report contains sensitive observations. Use an export for the exact portion covered by the reference. The elapsed time here comes from the saved session processing time. Options that change analysis apply only to new runs.

Compare delay alongside recognition. Decoder delay measures when caption output became available. Display delay requires desktop paint acknowledgements, available when scoring a desktop export. Each distribution reports the median and 95th percentile for observed caption versions. The JSON includes delays from both the start and end of each span. Missing captions have no latency sample. `finish_seconds` includes queue draining and any file repair. Unpaced runs measure throughput, with no live delay estimate.

## Check false captions

For a negative control use a recording with no speech or mouthed words. Include natural movements such as chewing, a smile and head turns. Try a quiet room and then non-speech noise. A muted video of someone actually talking is a positive test for lip reading.

```bash
./bin/benchmark no-speech.mp4 --silence --expect both --paced
```

The tool divides the number of recognized words by the session duration in minutes. It reports `quiet` or `false_positive` for available tracks. Review input coverage and skip reasons before interpreting zero false words. A decoder that rejected every frame provides little evidence about its performance on a visible person.

## Read the results

Word error rate (WER) is the minimum number of word insertions, deletions and substitutions divided by the reference word count. Lower is better. Extra words can drive WER above 100%. The tool compares each track with the reference independently, sorting by start time, case-folding Unicode text, dropping apostrophes and treating other punctuation as word boundaries.

| Track status | Interpretation |
| --- | --- |
| `decoded` | At least one word was returned. Missing words count as errors. |
| `abstained` | The input and model were available but produced no words. All reference words count as deletions, so WER is 100%. |
| `unavailable` | A required input or decoder was absent, disabled or failed and returned no words. WER and false words per minute are unavailable. |

For each track, sum edits and divide by the total reference word count across decoded and abstained clips. Report unavailable clips separately. Hold out speakers and sessions while tuning. Repeat tests under different lighting, viewing angles, speech speeds, partial occlusion and noise. A single recording cannot establish general accuracy.

`processed_fraction` measures analyzed frames divided by input frames. For each signal, `face_fraction` and its counterparts use analyzed frames as the denominator. The corresponding `face_input_fraction` fields use all decoded input frames. Review `observed_seconds`, `skip_counts`, queue peaks and dropped work alongside those rates. A quality gate passing measures coverage. To evaluate movement accuracy, annotate visible events independently and compare times, misses and false positives. This tool does not evaluate emotion or truthfulness.

## Repeat and automate

```bash
./bin/benchmark interview.mp4 --reference-file english.txt --expect both --paced --json > metrics.json
```

JSON stores final scores in `tracks`, paced scores in `live_tracks` when available, WER and coverage as ratios and unavailable measurements as `null`. The benchmark deletes its temporary session report after a new run. Metrics omit transcripts and reference text, though diagnostics can include file paths. Use a reference file for private speech because command-line text may remain in shell history.

Exit status 0 means the requested final tracks returned words for a spoken reference or stayed quiet for a negative control. Status 1 means that check failed. The default `--expect either` requires words from at least one track for speech. For a negative control it requires at least one available track and all available tracks to stay quiet. Status 2 indicates an input, analyzer or report error. Inspect live results separately alongside the final check. Keep the clips, model versions, device settings and CPU load consistent when comparing builds.

## Evaluate visible events

Use a full JSON export and independent event annotations from the same continuous recording. Choose one timing convention per label and apply it consistently, for example the instant of maximum eyelid closure. Here is a sample annotation file for a clip longer than 3.8 seconds.

```json
{
  "labels": ["Blink-like closure"],
  "events": [
    {"t": 1.2, "label": "Blink-like closure"},
    {"t": 3.8, "label": "Blink-like closure"}
  ]
}
```

```bash
./bin/evaluate_events report.json annotations.json --tolerance 0.2
```

Use the exact event names from the report. A `labels` list limits evaluation to the categories you annotated. Without it, the tool evaluates every category that was predicted or annotated. For a negative control, keep the desired `labels` and provide an empty `events` array. Review coverage and event eligibility before interpreting a zero count.

Timestamps use seconds from the start of the recording. A match needs the same label and a timestamp within the tolerance, inclusive. The default tolerance is 0.2 seconds. The evaluator pairs each prediction with at most one annotation, maximizing the number of matches and then minimizing total absolute timing error. The JSON includes counts, precision, recall, F1, mean absolute timing error and false positives per minute by label and overall. Undefined ratios appear as `null`. Exit status 0 means the comparison completed. Status 2 indicates invalid input or a processing error.

## Isolate the caption decoders

```bash
./bin/compare_decoders --audio
./bin/compare_decoders --crops test.parquet --offset 0 --limit 100
```

The first diagnostic runs four synthetic English sentences through speech detection and transcription with automatic language selection. It requires FFmpeg with the `flite` filter. The second scores greedy CTC, the earlier width-four CTC beam, and joint CTC and attention decoding on the same visual encoder pass. The example takes the first 100 aligned clips in a labeled LRS3 shard. Use a zero-based `--offset` to skip development rows. The comparison fixes the joint width at eight even if the desktop has a local speed override. Aggregate error rates across shards by dividing the sum of word edits by the sum of reference words. It requires the native DuckDB command-line tool on `PATH`. Use a local dataset you have permission to process. Pass `--models DIRECTORY` to override the default `models/` or `LIE2ME_MODELS` path. [Visual speech](VISUAL-SPEECH.md) describes the expected file layout. These two checks isolate specific stages. Use actual recordings and the full benchmark to assess live quality.
