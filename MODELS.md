# Models in Lie2Me

A fully prepared checkout has 15 files under `models/`. Git tracks the [catalog](models.tsv) with recovery sources and checksums. Desktop downloads go to the profile’s `model-packs/` folder. The models run locally. English lip reading uses [Auto-AVSR weights restricted to non-commercial research](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx). See [model credits](vendor/licenses/model-sources.txt) for attribution.

## In the desktop app

Use **Model setup** to choose which models run. The choices apply to your next session and persist in your local profile. Turn a model off to skip it without deleting its files. The Lie Meter and Practice lab may still use the speech detector to measure pitch when audio transcription is off.

**FMAE ViT-Large** is the default facial expression model. It needs **Face & body tracking** to locate the face. Turn off FMAE to use the faster MobileFaceNet model included with tracking. Turning off tracking pauses both classifiers and preserves your FMAE preference.

Both models score seven visible expressions. The scores can be wrong even when one class dominates, particularly with poor lighting, a side view or a partially covered face. Neither model measures stress or truthfulness. The separate stress comparison uses the participant's own practice labels.

**Check for updates** verifies local files and requests model metadata from Google Cloud Storage and Hugging Face. It never sends session data. It checks for new generations of the face and pose models and compatible revisions of FMAE, Whisper Base and Auto-AVSR. New formats with different vocabularies or preprocessing require an app release. MobileFaceNet, the speech detector, alignment template, visual attention decoder and token table are versioned with the app. Visual encoder updates must provide compatible hidden features and vocabulary.

Select **Update** for an available release. Select **Install** for a missing model, **Repair** for a damaged one or **Reinstall** for a working model. Repairs can restore the included version of a damaged update. The app reuses verified local files first and downloads missing files from the publishers when necessary. Downloads use HTTPS. A failed or canceled job leaves the previous active selection in place.

## FMAE ViT-Large for RAF-DB

Mang Ning, Albert Ali Salah and Itir Onal Ertugrul released the [RAF-DB expression checkpoint](https://huggingface.co/forever208/FMAE-IAT/blob/cbde05c055692d91a5155ee2007d3f104c07f4cd/FMAE_RAFDB.pth) through [FMAE-IAT, their project for facial behavior understanding](https://github.com/forever208/FMAE-IAT). The [publisher's model card](https://huggingface.co/forever208/FMAE-IAT/blob/cbde05c055692d91a5155ee2007d3f104c07f4cd/README.md) lists [Creative Commons Attribution 4.0 International](https://creativecommons.org/licenses/by/4.0/) for the checkpoint. A [local copy of the license](vendor/licenses/CC-BY-4.0.txt) is included.

Lie2Me runs the seven-class RAF-DB classifier locally using [ggml](vendor/README.md). In Automatic mode it tries discrete graphics, integrated graphics and then the CPU. The [graphics processor selector](README.md#choose-a-graphics-processor) changes that choice for future sessions. If FMAE is unavailable, MobileFaceNet can continue scoring expressions while face tracking is running. The expression card identifies the active model. Switching to MobileFaceNet can improve responsiveness on slower computers.

A verified local `fmae-rafdb.bin` is ready to use. If the updater needs a fresh copy, allow about 5 GB of free space for the temporary checkpoint and the extracted model. Only the 1.21 GB inference file needs to remain after conversion.

1. The updater checks `FMAE_RAFDB.pth` in the authors' Hugging Face repository. It offers an update when the checkpoint digest changes and the size remains compatible. A model card edit alone leaves the installed version unchanged.
2. For a download it pins the publisher's revision, then checks all 3,644,093,965 bytes against the published SHA-256. The [bundled revision's digest](include/fmae_weights.hpp) is `353841f082ec23b6095f928da489814a1db32da36dd6d4410c70cee75a0f5677`.
3. The [native converter](src/fmae_weights.cpp) checks the serialized metadata and expected tensor layout without executing code or deserializing Python objects. It copies the FP32 inference tensors unchanged into a 1,213,235,228-byte file, omitting optimizer state, the unused ImageNet head and training metadata.
4. Lie2Me checks the result and tests inference before activating the model. The bundled output hash is in [models.tsv](models.tsv). The updater records the output hash of each accepted revision for offline checks. A change to the checkpoint layout requires a compatible app release.

## Storage and integrity

The original files stay with the app. Updates and repairs that require separate files use a private model folder under `~/Lie2Me/model-packs/`. The profile's `models.json` stores selections and installation records separately from appearance, layout and graphics preferences. The app checks model sizes and SHA-256 hashes when opening the desktop. It records each result in `model-checks.json` with the file's size and dates, so an unchanged file is not read again at every start. All files are read in full again once a week in the background, and by **Check for updates**. A dropped download resumes where it stopped, with up to five spaced attempts. What a crash leaves behind is removed at the next start. It tests each newly prepared model locally before switching versions, then removes the superseded private files. Reinstalling the included version does not normally keep a second copy.

If an older private vision pack has working face and pose models but lacks MobileFaceNet, the app adds a verified copy of the bundled `expression.onnx` on startup. This works offline and preserves the existing models and settings. **Repair** is available if any file fails verification.

The desktop accepts only fixed model families. For replacements, it uses the publisher's immutable revision and LFS SHA-256 for Hugging Face, or an exact Google object generation, size and provider checksum for MediaPipe. It records SHA-256 for subsequent offline checks. A canceled check can be retried from the same page.

The visual model includes a 65,830,808-byte INT8 attention decoder. If neither the included nor the installed decoder passes verification, **Repair** requests only bytes 708836480–969252067 of the pinned checkpoint. The native converter reads fixed tensor locations from the verified 260,415,588-byte range. It never runs code from the archive. A second checksum verifies the converted decoder. The temporary range is discarded. An interruption leaves the previous selection intact.

## Developer verification

The development tools and native updater share the [file catalog](models.tsv). Its columns are model group, relative path, size in bytes, SHA-256 and recovery source. The Whisper revision record is generated from the pinned commit. A developer can use `./setup.sh --check` for an offline audit or set `LIE2ME_MODELS` to an alternative folder before launching. These are optional development tools.

## Bundled sources

| Component | Source |
| --- | --- |
| Face and pose | MediaPipe [face landmarker](https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task) and [pose landmarker lite](https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task), float16 version 1 |
| Default expressions | [FMAE ViT-Large, RAF-DB](https://huggingface.co/forever208/FMAE-IAT/tree/cbde05c055692d91a5155ee2007d3f104c07f4cd) by Ning, Salah and Ertugrul. Repacked as `fmae-rafdb.bin` under [CC BY 4.0](vendor/licenses/CC-BY-4.0.txt) |
| Lightweight expressions | OpenCV Zoo [Progressive Teacher with MobileFaceNet](https://github.com/opencv/opencv_zoo/tree/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/facial_expression_recognition), July 2022 ONNX model, bundled as `expression.onnx` under [Apache 2.0](vendor/licenses/opencv-zoo.txt) |
| Speech detection | [Silero VAD v6.2 from SYSTRAN](https://github.com/SYSTRAN/faster-whisper/commit/2eeafe05de1ec8d5e63b2a858cce4f4c6530da0d) |
| Multilingual audio | [Systran faster-whisper-base CTranslate2 conversion](https://huggingface.co/Systran/faster-whisper-base/tree/ebe41f70d5b6dfa9166e2c581c45c9c0cfc57b66) |
| Visual encoder and tokens | [Auto-AVSR LRS3 INT8 ONNX network and tokens](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx/tree/9359b251b8d9b8e2d63bada99013bb92eee3b087) |
| Visual attention decoder | [LRS3_V_WER19.1 checkpoint](https://huggingface.co/Amanvir/LRS3_V_WER19.1/tree/c0b413f56b164565865a63f00774ee55a9738cc5), six Transformer layers converted to CTranslate2 INT8 by [the native converter](src/attention_weights.cpp) |
| Visual alignment | [Auto-AVSR mean face](https://huggingface.co/spaces/mpc001/auto_avsr/blob/09481f3879d2c73a05cadc3ccf9b387dc44d6bff/pipelines/detectors/mediapipe/20words_mean_face.npy) and [MediaPipe short-range BlazeFace](https://storage.googleapis.com/mediapipe-models/face_detector/blaze_face_short_range/float16/1/blaze_face_short_range.tflite) |
