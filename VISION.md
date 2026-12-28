# Face and body measurements

## Getting a useful recording

Use one person with the camera fixed at eye height. Frame the eyes, mouth, shoulders and wrists if possible. With a wide frame, check that the face still spans enough pixels to resolve mouth movement. Even light from the front helps. A brief look away, an obstruction or a missed detection can interrupt a track. Unavailable measurements are omitted. Zero represents a measured low value.

The face and pose models run locally with chronological frame timestamps. The app estimates the shape and motion visible in each accepted frame. A value of 70% for smile is a model coefficient of 0.70 for raised lip corners. A person can smile while feeling tense. A high score alone cannot establish happiness, stress, deception or intent. An ordinary camera also cannot directly measure the electrical activity of individual facial muscles.

A camera or paced video normally queues up to three frames for tracking. To handle a brief slowdown, up to two more may wait when the oldest and newest queued frames are within 140 ms of one another. The lip reader has its own input queue and waits up to 240 ms for landmarks during playback. A sustained slowdown can still cause missing measurements. Files above 45 fps are analyzed at an evenly spaced share of their frames, such as 30 of 60 per second. On Linux, CPU expression inference runs at a lower priority so that tracking keeps its place. With automatic recovery enabled, Lie2Me can reprocess a local file after playback. Camera frames lost during a live session cannot be recovered.

## Expression & practice

**Face & body tracking** must find one visible face with usable eye and mouth landmarks. **FMAE ViT-Large** is the default classifier. Turn it off in **Model setup** for faster updates with MobileFaceNet. The card shows which model is active. See [model selection and updates](MODELS.md) for sources and hardware requirements.

The seven scores show relative matches for anger, disgust, fear, joy, neutral, sadness and surprise. They compete with each other. Even an unfamiliar expression can receive a strong match. Posed expressions, talking, lighting, camera angle and differences between people can affect the result. The percentages cannot establish what someone feels.

The independent `facial_tension` value is the geometric mean of brow lowering and lip pressing, smoothed with a 250 ms time constant. It measures their co-occurrence. For a comparison with the participant's self-reported stress, use [Practice lab](REFERENCE.md). Facial tension is excluded from the practice feature set and the Lie Meter. The live meter uses the expression scores as one cue, how unpleasant the face looks compared with earlier in the session. The practice feature set leaves them out.

### How expressions are scored

[Face alignment](src/expression.cpp) uses the eye centers, nose tip and lip corners to fit a similarity transform for the selected model. Bilinear interpolation samples the original RGB frame directly. The classifier skips crops spanning less than 56 source pixels per side or with less than 80% of the aligned image inside the frame.

| Model | Input | Inference |
| --- | --- | --- |
| FMAE ViT-Large, fine-tuned on RAF-DB | 224 × 224 RGB with ImageNet channel normalization, arranged as 196 patches of 16 × 16 pixels | [ggml](src/fmae.cpp) on a compatible integrated or discrete Vulkan GPU, Apple Metal GPU or CPU |
| [OpenCV Zoo MobileFaceNet](https://github.com/opencv/opencv_zoo/tree/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/facial_expression_recognition) | 112 × 112 RGB scaled to −1 through 1 | ONNX Runtime on the CPU |

Lie2Me maps the RAF-DB output order to the same seven categories as MobileFaceNet and applies softmax to obtain relative scores. It uses one classifier at a time. If FMAE fails during inference, MobileFaceNet takes over for the rest of the session. Scores before and after a switch can differ even for the same facial movement.

### Timing and summaries

During continuous tracking, both models sample at intervals of at least 120 ms of video time. A recovery pass on a CPU can space FMAE up to 960 ms apart. A 180 ms exponential filter reduces flicker. Face loss, ambiguous tracking, a blocked eye or mouth, a large face jump or a gap over 250 ms clears the filter.

For cameras and paced playback, FMAE runs in a separate worker. While it processes a crop, only the newest waiting crop is kept. The display can lag the preview or miss a brief expression. Scores stay blank until a result arrives and are withheld when the most recent result is more than 1.5 seconds old. Losing the track invalidates outstanding results. In `--fast` file analysis, Lie2Me waits for each sampled crop to finish.

Session and one-second means weight frame scores by duration and omit gaps. Sample counts reflect frames carrying a valid score, including frames that reuse the latest filtered result. The JSON and CSV fields use the `expression_` prefix.

## How to interpret the signals

| Signal | Calculation | Limitation |
| --- | --- | --- |
| Smile, frown, cheek lift, brow lowering, eye closure, lip press | Mean of the corresponding left and right facial blendshape coefficients | One-sided movement may be attenuated |
| Legacy smile score (`happy` in JSON and CSV) | 0.8 × smile + 0.2 × cheek lift − 0.5 × frown, minus the person's resting level (10th percentile of recent values, 0.08–0.25), divided by 0.55, clipped to 0–1 and smoothed with a 0.25 s time constant | Retained for older readers. The card uses the classifier’s `expression_joy` instead |
| Brow raise | Mean of inner and both outer brow raise coefficients | Glasses, shadows and head tilt can perturb tracking |
| Pucker, jaw opening | Individual mouth and jaw blendshapes | These also change during ordinary speech |
| Head yaw and pitch | Direction of the face normal from the model's transformation matrix, in degrees. Positive yaw points toward image right and positive pitch points up | Estimated in camera coordinates. Missing or distorted matrices yield no angle |
| Head turn | Absolute yaw divided by 40°, capped at one. Without a usable matrix, the fallback uses projected nose offset divided by 0.32 times the outer eye separation | A normalized turn indicator. The fallback depends on facial geometry |
| Head and shoulder roll | Angle of the respective line in image pixels, in degrees, positive clockwise | Camera roll affects both |
| Shoulder tilt | Absolute shoulder roll divided by 30 degrees, capped at one | Perspective and cropping can bias the reading |
| Raised hand | Height of the highest visible wrist perpendicular to the shoulder line in shoulder spans, plus 0.5, clipped to 0–1 | A score of 0.5 means shoulder level |
| Hand motion | Maximum wrist displacement relative to shoulder midpoint, angle and scale, across 75–220 ms | A wrist must stay visible through the observed interval |
| Torso motion | Shoulder midpoint shift and apparent scale change across 75–220 ms | Camera motion can resemble body movement |
| Mouth motion | Change in lip separation, width, jaw opening, funnel and pucker across 60–155 ms | Useful as a movement gate. Chewing and yawning can trigger it |

Motion scores ignore small changes to reduce jitter. They use elapsed frame time and clip to 0–1. The thresholds in `src/vision.cpp` are engineering heuristics. Data from different cameras, participants or recording conditions can produce different ranges. File tracking follows source frame timestamps. The separate visual speech decoder samples at 25 fps. Low source frame rates and missed frames still limit how briefly a movement can be seen.

The legacy smile baseline samples at most once per 100 ms over the last 36 seconds. It starts adapting after 30 valid samples spanning at least three seconds. The estimator uses only frames with both eye and mouth coverage. It discards the personal baseline on face loss, an abrupt face jump, multiple subjects or a sustained lack of usable measurements. A blocked region has no score. Its previous value is excluded from smoothing when the region becomes visible again.

## What triggers an event

A brief movement requires a recent baseline of at least three samples over 120 ms. The estimator keeps up to 550 ms of recent history. Its rising threshold is the larger of the channel floor and six times the median absolute deviation. It needs at least two elevated observations and a return near baseline at least 45 ms after the first threshold crossing. If a movement remains elevated at the dwell threshold, the brief-event detector stops. The dwell threshold is 500 ms for eye closure, 460 ms for brows and lip corners, and 420 ms for cheek lift. The first observed return can fall one sampling interval beyond this boundary. This allows a direct transition between brief and held gestures. Held gestures also require sufficient amplitude. The event records the peak timestamp and change from baseline. A 150 ms cooldown limits repeated detections.

Rapid movement detection requires an outer eye span of at least 68 pixels, a frame gap of at most 130 ms and stable eye position, head roll, nose offset and apparent scale. The eye and mouth gates operate separately. A hand covering the mouth can interrupt lip measurements while preserving a visible blink. A broad change at three or more image borders suspends rapid facial measurements. The detector compares the current frame with its predecessor and a sample up to 180 ms earlier.

For body motion, the tracker estimates background translation only after detecting a broad change. Four separate textured corner patches must agree on a unique shift of up to 12 pixels per axis between consecutive frames. The tracker subtracts that shift from shoulder-center displacement and keeps wrist measurements relative to the shoulders. The camera-motion flag stays active, so the live meter pauses visual scoring even when compensation succeeds. The tracker withholds movement scores when the shift is ambiguous, the patches disagree as in a zoom, or the image lacks sufficient texture for matching. Exposure changes can trigger the veto. Subtle movement against a plain background can escape detection. A fixed camera remains preferable.

Frame sampling, dropped frames, motion blur and landmark error can miss or create events. A 25 fps source has one observation every 40 ms. Treat a short event as a cue to inspect the surrounding video. The app does not assign a hidden meaning to an event.

## Tracking coverage

The detectors each look for up to two subjects. Two visible faces or body tracks suspend facial and pose scoring. A strong disagreement between the facial and body nose estimates does the same. This is a single-subject workflow without persistent identity verification. A missed second detection or an edit between two people may still mix signals.

Face and pose inference run in parallel. Each graph processes one frame at a time. The face graph runs on every analyzed frame. In paced operation, when recent processing time consumes at least 85% of the observed frame interval, the pose graph can skip one frame after a clear face or a tracked shoulder pair. At 130% of the interval it can skip up to two consecutive frames. A pose up to 85 ms old can still veto a mouth or eye measurement. It contributes no new pose scores, landmarks or event observations. A conflict, camera motion or loss of face tracking forces a fresh pose check on the next frame. A second person visible only to the pose detector can be missed during a skipped interval. Unpaced analysis runs both face and pose inference for every analyzed frame. For files reporting at least 20 fps on machines with at least four available logical processors, two independent pose graphs handle alternating frames. One face graph processes all frames in order, and the measurement history is updated in timestamp order. An odd last frame still gets both checks. The pose graphs retain separate temporal state, so results can differ slightly from the single-graph path.

Pose measurements require two in-frame shoulders at least 28 pixels apart. Landmarks with reported visibility or presence below 0.6 are excluded. Wrist coverage requires at least one visible wrist. Full torso coverage requires both hips as well as both shoulders. Shoulder motion can still be available when the hips are cropped.

The mouth gate requires a 40-pixel outer eye span, 24 pixels between eye centers, 24-pixel lip width, a head turned at most 40° to either side and 25° up or down, sufficient local contrast and no tracked hand point near the mouth. Eye measurements have separate contrast and hand checks. Both can miss other kinds of occlusion. The 12-dimensional lip feature vector combines six normalized distances and six shape coefficients. Accepted frames can supply four alignment points to the visual speech decoder, which reads image sequences. The decoder needs a more frontal mouth, so it gets no frames turned more than 30°. In courtroom footage, the coefficients were as steady from 30° to 40° as from 20° to 30°. Beyond 40° the two eyes no longer agreed.

## Running the checks

After building the native application with tests enabled, run the following from the source directory.

```bash
ctest --test-dir build -R '^vision$' --output-on-failure
```

The test injects synthetic landmarks and images to check regional tracking, event timing, pose angles, baseline adaptation, ambiguity and camera motion. It then runs the face and pose graphs and the fallback face detector on blank RGB frames with local model files. The same test runs directly with `./build/test_vision ./models`. Omitting the model directory skips the graph checks. These tests verify implementation behavior. Measuring accuracy on people requires annotated recordings.

For a practical check, record stillness, blink twice, hold a smile for two seconds, lift one hand above the shoulder and then turn away. Compare event timestamps with the recording and confirm that unavailable measurements stop updating when the face leaves view. Repeat with another person entering the frame. Count false positives during stillness and misses on manually marked gestures before trusting comparisons across runs.

## Measuring movement event accuracy

Independently mark the events in a consenting participant's recording, using seconds from the same media clock as the exported `report.json`. Match the timestamp convention in the detector. Mark the peak for brief movements and the moment a sustained movement reaches its dwell threshold for held events. Choose the timing tolerance before inspecting predictions. For example, save this synthetic example as `annotations.json`.

```json
{
  "labels": ["Blink-like closure", "Wrist above shoulder"],
  "events": [
    {"t": 1.42, "label": "Blink-like closure"},
    {"t": 3.86, "label": "Wrist above shoulder"}
  ]
}
```

```bash
./bin/evaluate_events report.json annotations.json --tolerance 0.20
```

The tool reads the two JSON files. It matches events one to one by exact label within the allowed time difference, maximizing the number of matches and then minimizing total absolute timestamp error. It reports precision, recall, F1, mean absolute timestamp error in seconds and false positives per minute of total recording time for each label and overall. An undefined measure is `null`. These scores describe visible events only.

Annotate every occurrence of each selected label throughout the recording. An empty `events` array tests for false detections during stillness. Omit `labels` only when all movement types are annotated. Then every predicted label is scored. Compare tracking coverage alongside these metrics since missing observations can reduce both false alarms and recall.

## Model provenance

The C++ implementation calls the bundled MediaPipe Tasks 0.10.32 library through its C interface. The layout declarations and build-time checks in `include/mp_abi.hpp` correspond to the 64-bit Linux build. Recheck them and run the real-model tests before upgrading the library.

The app uses Google's version 1 float16 [Face Landmarker](https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task) and [Pose Landmarker Lite](https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task) bundles. The [face model card](https://huggingface.co/litert-community/MediaPipe-FaceLandmarker) and [pose model card](https://huggingface.co/litert-community/MediaPipe-PoseLandmarker-Lite) identify Apache 2.0 as their license.

The separate BlazeFace fallback uses `models/vsr/blaze_face_short_range.tflite` to locate eyes, nose and mouth for visual speech when the mesh is unavailable. It rejects multiple detections. Fallback detections do not create expression or pose scores.
