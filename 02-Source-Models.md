# 02 · Source models and inference in Lie2Me

**Lie2Me v0.1.2 · Technical paper · Model provenance, mathematical analysis and measurements**

## Abstract

Lie2Me has three distinct inference problems. It estimates visible geometry and expression categories from an image, generates text from a sampled waveform, and generates English text from a sequence of mouth images. A fourth, participant-specific estimator compares measurement windows with labeled practice examples. These problems differ in what constitutes a correct answer. A point can be localized, a word transcribed and a practice label retrieved without establishing the truth of a statement.

This paper traces the 15 installed model files to their publishers, derives the transformations that connect them and identifies where approximations enter. Two design choices have measurable consequences. On one Ubuntu laptop a synchronous expression update took a median **9.49 ms** with MobileFaceNet on the CPU and **51.63 to 629.98 ms** with FMAE across three processors. In a separate, historical comparison on 1,081 prealigned clips, joint visual decoding reduced word errors from 2,478 to 2,106. The first experiment measures compute time. The second concerns a particular decoder and sample. Neither ranks the expression models by accuracy.

> **Use restriction.** The [publisher of the visual speech encoder](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx) restricts the weights to non-commercial research. Treat the visual speech pack accordingly. The [upstream project](https://github.com/mpc001/auto_avsr#license) distinguishes its Apache-2.0 code from the terms attached to pretrained models. Keep this distinction when sharing a build.

[Catalog](#1-scope-and-reproducibility) · [Tracking](#2-locating-a-participant-and-measuring-movement) · [Expressions](#3-two-approaches-to-the-same-expression-vocabulary) · [Speech](#4-speech-activity-pitch-and-english-captions) · [Lip reading](#5-visual-speech-without-an-audio-input) · [Practice](#6-the-local-estimator-that-has-no-downloaded-weights) · [Dependencies](#7-native-dependencies-and-device-selection) · [Measurements](#8-measurements-and-interpretation)

## 1. Scope and reproducibility

The unit of analysis is the baseline model set in [`models.tsv`](models.tsv). A **model** here means an estimator together with the input representation, weights, output interpretation and inference procedure needed to reproduce a prediction. One task archive can contain several networks. Conversely, one decoder may need several files. The catalog includes a generated revision record and a geometric template. Calling these 15 separately trained networks would overcount some components and miss others.

The audit checked file lengths and SHA-256 digests against the local catalog, inspected the task archives and ONNX graphs, and followed the C++ inference calls. The observed total was **1,646,194,079 bytes**. Sizes below are installed bytes, independent of filesystem allocation, transient conversion space, runtime libraries and working memory. The full pinned URLs and digests are in the catalog. Revision prefixes below identify the matching upstream entries.

| Catalog group | Installed files relative to `models/` | Bytes | Origin and version |
| --- | --- | ---: | --- |
| `vision` | `face_landmarker.task` | 3,758,596 | Google [Face Landmarker](https://huggingface.co/litert-community/MediaPipe-FaceLandmarker), FP16 v1 |
| `vision` | `pose_landmarker_lite.task` | 5,777,746 | Google [Pose Landmarker Lite](https://huggingface.co/litert-community/MediaPipe-PoseLandmarker-Lite), FP16 v1 |
| `vision` | `expression.onnx` | 4,791,892 | [OpenCV Zoo](https://github.com/opencv/opencv_zoo/tree/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/facial_expression_recognition), July 2022, `48b10fa5` |
| `expression` | `fmae-rafdb.bin` | 1,213,235,228 | [FMAE-IAT RAF-DB checkpoint](https://huggingface.co/forever208/FMAE-IAT/tree/cbde05c055692d91a5155ee2007d3f104c07f4cd), `cbde05c0`, locally repacked |
| `audio` | `silero_vad_v6.onnx` | 1,249,744 | Silero v6.2 via [SYSTRAN](https://github.com/SYSTRAN/faster-whisper/commit/2eeafe05de1ec8d5e63b2a858cce4f4c6530da0d), `2eeafe05` |
| `audio` | `whisper/model.bin`, `whisper/config.json`, `whisper/vocabulary.txt`, `whisper/tokenizer.json`, `whisper/revision.txt` | 147,882,987 | [SYSTRAN Whisper Base](https://huggingface.co/Systran/faster-whisper-base/tree/ebe41f70d5b6dfa9166e2c581c45c9c0cfc57b66), `ebe41f70`, plus local revision record |
| `lips` | `vsr/blaze_face_short_range.tflite` | 229,746 | Google [BlazeFace Short Range](https://huggingface.co/litert-community/MediaPipe-FaceDetector-BlazeFace-Short-Range), FP16 v1 |
| `lips` | `vsr/20words_mean_face.npy` | 1,168 | [mpc001 Auto-AVSR demo](https://huggingface.co/spaces/mpc001/auto_avsr/tree/main/pipelines/detectors/mediapipe), `09481f38` |
| `lips` | `vsr/lipread_ctc.int8.onnx`, `vsr/tokens.json` | 203,436,164 | [eschmechel ONNX export](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx/tree/9359b251b8d9b8e2d63bada99013bb92eee3b087), `9359b251` |
| `lips` | `vsr/attention.int8.bin` | 65,830,808 | [Amanvir checkpoint mirror](https://huggingface.co/Amanvir/LRS3_V_WER19.1/tree/c0b413f56b164565865a63f00774ee55a9738cc5), `c0b413f5`, locally converted |

The [catalog implementation](src/model_catalog.cpp) permits selected provider updates. The [model manager](src/model_manager.cpp) stages, checks and probes replacements. For reproducible comparisons retain the **active** file digests, model switches, processor actually used and input timestamps. An installed override can supersede the table. Matching digests establish agreement with the recorded files. They say nothing about the quality of an annotation or the suitability of a license for another use.

## 2. Locating a participant and measuring movement

### 2.1. Producers and outputs

The [MediaPipe framework](https://arxiv.org/abs/1906.08172) of Camillo Lugaresi and colleagues at Google hosts several related predictors. The following credits distinguish research lineages from the creators named on the released model cards.

* **Detection.** Valentin Bazarevsky, Yury Kartynnik, Andrey Vakunov, Karthik Raveendran and Matthias Grundmann developed [BlazeFace](https://arxiv.org/abs/1907.05047). Google's [short-range model card](https://storage.googleapis.com/mediapipe-assets/MediaPipe%20BlazeFace%20Model%20Card%20%28Short%20Range%29.pdf) names Bazarevsky as the model creator and Kartynnik and Artsiom Ablavatski as card providers. The detector inside the installed face task is byte-for-byte identical to the standalone detector in `vsr/`. The latter lets visual speech run when full tracking is disabled or compatible annotations are missing.
* **Facial surface.** Yury Kartynnik, Artsiom Ablavatski, Ivan Grishchenko and Matthias Grundmann described the [monocular face mesh](https://arxiv.org/abs/1907.06724). Google's [FaceMesh V2 card](https://storage.googleapis.com/mediapipe-assets/Model%20Card%20MediaPipe%20Face%20Mesh%20V2.pdf) credits Geng Yan and Ivan Grishchenko. The installed task combines the detector, a 478-point surface predictor, canonical geometry metadata and the following blendshape model.
* **Blendshapes.** Ivan Grishchenko, Geng Yan, Andrei Zanfir and Eduard Gabriel Bazavan are credited on Google's [Blendshape V2 card](https://storage.googleapis.com/mediapipe-assets/Model%20Card%20Blendshape%20V2.pdf). The [Blendshapes GHUM paper](https://arxiv.org/abs/2309.05782) also credits Nikolai Chinaev, Karthik Raveendran, Matthias Grundmann and Cristian Sminchisescu. The predictor maps selected landmarks to 52 facial shape coefficients. A jaw-opening coefficient and a smile coefficient can both be high. They do not compete for unit mass.
* **Body.** Valentin Bazarevsky, Ivan Grishchenko, Karthik Raveendran, Tyler Zhu, Fan Zhang and Matthias Grundmann introduced [BlazePose](https://arxiv.org/abs/2006.10204). Grishchenko and colleagues describe the [GHUM extension](https://arxiv.org/abs/2206.11678). Google's [BlazePose GHUM 3D model card](https://storage.googleapis.com/mediapipe-assets/Model%20Card%20BlazePose%20GHUM%203D.pdf) credits Bazarevsky, Grishchenko and Eduard Gabriel Bazavan. The Lite task contains a person detector and a 33-landmark predictor. Lie2Me uses projected landmarks including the shoulders and wrists and disables mask output.

These Google model cards specify Apache License 2.0. The [MediaPipe runtime notice](vendor/licenses/mediapipe.txt) is recorded separately. The [task declarations](include/mp_abi.hpp) request CPU execution, two face and pose candidates in video mode, blendshapes and transformation matrices. Allowing a second candidate makes some ambiguous scenes detectable. The [tracker](src/vision.cpp) seeks a usable single participant. A missed second face remains possible. The Lite geometry model supplies anchors for motion and alignment with no need to estimate per-pixel foreground masks. A heavier pose model would merit a paired test of joint localization error, missed observations and latency under the same framing.

### 2.2. Why a similarity fit is useful

A classifier trained on centered faces can receive nuisance variation from head translation, roll and image scale. The [expression sampler](src/expression.cpp) fits five points, the two eye centers, nose tip and two lip corners. The [mouth sampler](src/lips.cpp) fits four using a mouth center. Both use a rotation and uniform scale followed by translation. A full affine transform could also shear the mouth, altering precisely the shape being measured.

**Proposition 1 (least-squares alignment).** Encode planar points by complex numbers $x_i,y_i$. For fixed correspondences and $D=\sum_i |x_i-\bar x|^2>0$, the minimizer of $\sum_i |a x_i+b-y_i|^2$ is

$$
a=\frac{\sum_i\overline{(x_i-\bar x)}(y_i-\bar y)}{D},
\qquad b=\bar y-a\bar x .
$$

**Proof.** Centering splits the objective into a term independent of $b$ and $n|b+a\bar x-\bar y|^2$. Setting the latter to zero leaves $D|a|^2-2\mathrm{Re}(\bar a C)+\sum_i|y_i-\bar y|^2$, where $C$ is the numerator above. Completing the square gives $D|a-C/D|^2$ plus a constant. If $a\ne0$, multiplication by $a$ scales distances by $|a|$ and rotates directions by its argument. Its real matrix has determinant $|a|^2>0$, excluding reflections. $\square$

Lie2Me fits template-to-image coordinates directly for expressions. It fits image-to-template coordinates for speech and inverts the result for sampling. With noisy correspondences these objectives can differ. Both sample the original pixels with bilinear interpolation. Expression crops must span at least 56 source pixels and retain at least 80% coverage. There is no analogous guarantee for out-of-plane rotation, drift, obstruction or an erroneous anchor. Robust fitting offers an alternative when outliers dominate. Four points leave little redundancy for identifying one.

For body motion, let $m$ be the shoulder midpoint and $s$ the nonzero directed shoulder vector in the image. The complex ratio $(w-m)/s$ describes a wrist $w$ in shoulder units. For a common transformation $z\mapsto az+b$ that preserves left-to-right shoulder ordering, the ratio becomes $a(w-m)/(as)$ and is unchanged. This explains why [shoulder-relative wrist motion](src/vision.cpp) can reject some camera movement. Small apparent shoulder spans amplify errors, and the separate torso signal deliberately retains motion of the midpoint and scale. [VISION.md](VISION.md) lists the associated gates and time windows.

## 3. Two approaches to the same expression vocabulary

### 3.1. FMAE and the cost of global context

Mang Ning, Albert Ali Salah and Itir Onal Ertugrul describe pretraining a facial masked autoencoder on Face9M and studying identity-adversarial training for action units in their [FG 2025 paper](https://arxiv.org/abs/2407.11243). Lie2Me selects their [FMAE model fine-tuned on RAF-DB](https://github.com/forever208/FMAE-IAT#finetune-fmae-on-fer-benchmarks). The task is seven-way image classification. The [RAF-DB work of Shan Li, Weihong Deng and JunPing Du](https://openaccess.thecvf.com/content_cvpr_2017/papers/Li_Reliable_Crowdsourcing_and_CVPR_2017_paper.pdf) explains how human observers supplied expression labels. Identity regularization in a research project does not guarantee anonymity or independence from identity in this checkpoint.

The architecture extends the [Vision Transformer](https://arxiv.org/abs/2010.11929) of Alexey Dosovitskiy and colleagues and the [masked autoencoder](https://arxiv.org/abs/2111.06377) of Kaiming He, Xinlei Chen, Saining Xie, Yanghao Li, Piotr Dollár and Ross Girshick. During masked pretraining, reconstructing withheld patches rewards representations that use visible context. During classification, Lie2Me supplies all patches and omits the reconstruction network. The attraction is that evidence from a brow and a distant mouth corner can interact in one attention layer. Whether this improves a particular webcam recording requires labeled tests.

**Why use a masked training objective?** Let $Z$ be the withheld patch target, $V$ the visible context including the mask, and $f(V)$ any square-integrable reconstruction. With $m(V)=E[Z\mid V]$, expanding the squared error gives

$$
E\lVert Z-f(V)\rVert^2
=E\lVert Z-m(V)\rVert^2+E\lVert m(V)-f(V)\rVert^2.
$$

The cross term vanishes because $E[Z-m(V)\mid V]=0$. Thus the best squared-error function of the visible patches is their conditional prediction of the hidden target. The gain over the best constant prediction is $E\lVert m(V)-E[Z]\rVert^2$. It is strictly positive only if context changes this prediction on a set of positive probability. This idealized argument explains a reason to learn spatial dependencies. It gives no classification bound for a finite trained network or for transfer to a new camera.

The [pinned weight card](https://huggingface.co/forever208/FMAE-IAT/raw/cbde05c055692d91a5155ee2007d3f104c07f4cd/README.md) lists [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The [authors’ training repository](https://raw.githubusercontent.com/forever208/FMAE-IAT/master/LICENSE) separately lists **CC BY-NC 4.0**. Preserve the distinction and clarify any uncertainty with the rights holders before commercial use. Lie2Me's [converter](src/fmae_weights.cpp) checks a specific serialized layout and copies the retained FP32 values unchanged from the 3,644,093,965-byte source. It excludes optimizer state, training metadata and the unused ImageNet head. This is a format change. Retain the author names, source, change description and [license](vendor/licenses/CC-BY-4.0.txt). This attribution concerns the weights, without granting access to the training images or implying author endorsement.

The [native graph](src/fmae.cpp) receives a $224\times224$ RGB crop. After scaling channels to $[0,1]$, it subtracts $(0.485,0.456,0.406)$ and divides by $(0.229,0.224,0.225)$ componentwise. Each $16\times16$ patch contributes 768 values. Projecting 196 such vectors to width $d=1024$, adding a class token and positional vectors gives $n=197$ rows. In each of 24 blocks, pre-normalized attention and a width-4096 GELU feed-forward transformation each have a residual connection. For a single head,

$$
A=\mathrm{softmax}_{\mathrm{row}}(QK^\top/\sqrt{64}),\qquad H=AV.
$$

There are 16 heads. The scale $1/8$ is the one in [Vaswani and colleagues' scaled dot-product attention](https://arxiv.org/abs/1706.03762) for this head width. With independent zero-mean, unit-variance query and key coordinates and independent products across coordinates, the unscaled dot product has variance 64. Division by eight restores unit variance. This calculation motivates the scale under an idealization. Learned coordinates need not be independent. Each row of $A$ sums to one with nonnegative entries, so each row of $H$ lies in the convex hull of the value vectors before projection and residual addition.

The class token participates in attention. The classifier then **averages only the 196 patch rows**, normalizes the mean and projects to seven logits. Replacing the mean with the class token would change the implemented estimator.

**Cost derivation.** Count a multiply-accumulate as one MAC and consider only the dense products. The query, key, value and output projections require $4nd^2$ MACs per block. Two feed-forward matrices require $8nd^2$. The two attention products together cost $2n^2d$. Including input and output projections gives

$$
196\cdot768d+24(12nd^2+2n^2d)+7d
=61{,}553{,}695{,}744\ \mathrm{MACs}.
$$

At this crop size the attention products contribute only $n/(6d+n)\approx3.1$% of those block MACs. Quadratic growth with sequence length alone is a poor explanation of this model's cost. The tensor stream holds $1{,}213{,}235{,}228/4=303{,}308{,}807$ FP32 scalars. It accounts for 73.7% of all catalog bytes. These arithmetic counts exclude activation evaluation, memory traffic, parallelism and device transfers.

### 3.2. MobileFaceNet and latency

Sheng Chen, Yang Liu, Xiang Gao and Zhen Han proposed [MobileFaceNets](https://arxiv.org/abs/1804.07573) for compact face verification. Lie2Me uses a seven-expression adaptation from [OpenCV Zoo](https://raw.githubusercontent.com/opencv/opencv_zoo/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/facial_expression_recognition/README.md). The Zoo credits Jing Jiang for Progressive Teacher and Chengrui Wang for this ONNX implementation. [Jing Jiang and Weihong Deng](https://arxiv.org/abs/2205.14361) describe learning from unlabeled examples while progressively selecting labeled examples under label noise. This refers to training. A single exported network executes at inference. The July 2022 file carries the directory's [Apache-2.0 license](vendor/licenses/opencv-zoo.txt).

The [CPU path](src/expression.cpp) maps $112\times112$ RGB to $p/127.5-1$. The installed graph has 50 `Conv` nodes, 33 `PRelu` nodes and a final `Gemm`. The ONNX file is about 253 times smaller than the FMAE tensor stream by byte count. For one reason compact networks can reduce compute, consider the [MobileNet depthwise factorization](https://arxiv.org/abs/1704.04861) described by Andrew Howard and colleagues. A dense $k\times k$ convolution from $C$ to $D$ channels costs $k^2CD$ MACs per output location. A single filter per input channel followed by a pointwise projection costs $k^2 C+CD$, a ratio $1/D+1/k^2$. This is a layer-level comparison. It excludes expansion, strides and other operations. The factorization constrains which dense kernels are representable.

### 3.3. What the display preserves

Lie2Me remaps the RAF-DB outputs by zero-based indices $(5,2,1,3,6,4,0)$ to the [common order](include/expression.hpp) of anger, disgust, fear, joy, neutral, sadness and surprise. The [shared scoring code](src/expression.cpp) then uses, for finite logits $z$ and $m=\max_j z_j$,

$$
p_i=\frac{\exp(z_i-m)}{\sum_j\exp(z_j-m)},\qquad
s_t=e^{-\Delta t/0.18}s_{t-1}+(1-e^{-\Delta t/0.18})p_t .
$$

**Proposition 2 (normalization and time dependence).** The display vector stays in the probability simplex in exact arithmetic. For a fixed input distribution $p$ during uninterrupted tracking, the deviation $s_t-p$ depends on elapsed time alone.

**Proof.** Subtracting $m$ cancels a common scale in the ratio and bounds every exponential by one. At least one numerator equals one. Thus $p$ has nonnegative entries summing to one. Initialization sets $s=p$, and every update is a convex combination. Subtract $p$ at each step. The remaining factors multiply to $\exp(-\sum_j\Delta t_j/0.18)$, proving the claim. $\square$

The filter resets on invalidation or a result interval over 250 ms. Sampling is spaced by at least 120 ms of media time during continuous tracking. An automatic recovery pass on a CPU can widen that spacing to as much as 960 ms. A live FMAE worker keeps one replaceable waiting crop and suppresses results older than 1.5 seconds. If that withholds more than a quarter of the scores in a file, the recovery pass supplies them. In unpaced mode processing waits for sampled crops. A failed FMAE model can give way to MobileFaceNet. A time series crossing that change mixes two estimators. Even an exact simplex vector can be overconfident on an unfamiliar face. No calibration study here justifies interpreting a number as the probability of an internal emotion. See the [review by Barrett and colleagues](https://pubmed.ncbi.nlm.nih.gov/31313636/).

## 4. Speech activity, pitch and English captions

### 4.1. Deciding when to decode

The [Silero Team](https://github.com/snakers4/silero-vad) developed Silero VAD. The filename omits the patch revision, but the [SYSTRAN commit](https://github.com/SYSTRAN/faster-whisper/commit/2eeafe05de1ec8d5e63b2a858cce4f4c6530da0d) identifies v6.2. Both the [Silero model project](https://raw.githubusercontent.com/snakers4/silero-vad/master/LICENSE) and [faster-whisper](https://raw.githubusercontent.com/SYSTRAN/faster-whisper/master/LICENSE) carry MIT notices. The graph includes convolution, an LSTM and a sigmoid. The recurrent architecture traces to [Sepp Hochreiter and Jürgen Schmidhuber](https://pubmed.ncbi.nlm.nih.gov/9377276/). These operator observations do not establish the publisher's full training procedure.

[`SpeechGate`](src/audio.cpp) takes mono 16 kHz PCM in sub-blocks up to 100 ms. It constructs 20 steps of 512 samples, totaling 640 ms, and prepends 64 context samples to each step with zero fill at the start. The two 128-element recurrent states start at zero on each call. Each decision therefore depends on a finite rolling window. On the resulting speech scores $p_i$, its decision is

$$
g=\mathbf{1}\left[\max_{i=17,\ldots,20}p_i\ge0.5\right].
$$

The union of four threshold events contains each individual event. Thus the rule cannot miss a crossing caught by just the final step, and can admit more false activations. If the four individual false-crossing rates under a defined noise condition are $q_i$, then $\max_i q_i\le P(g=1\mid\text{noise})\le\min(1,\sum_i q_i)$ by inclusion and the union bound. Overlapping speech windows make independence implausible. No estimated $q_i$ is assumed.

On detector failure a $-52$ dBFS RMS threshold allows processing to continue. Energy alone can pass room noise. The learned gate provides temporal evidence for deciding whether to spend a Whisper pass. The segmenter retains up to 400 ms of lead-in, normally closes after 500 ms of quiet and seeks a low-energy boundary near 12 seconds of continuous input. A timing discontinuity over 25 ms flushes pending speech. Live previews at 3.2-second increments require repeated decoding. [AUDIO.md](AUDIO.md) describes the fallback and tests.

Pitch comes from a separate normalized autocorrelation. For centered samples, lag $\ell$ and overlapping vectors $u=(x_0,\ldots,x_{N-\ell-1})$, $v=(x_\ell,\ldots,x_{N-1})$, the statistic is $r_\ell=u^\top v/(\lVert u\rVert\lVert v\rVert)$ when both norms are positive. Cauchy–Schwarz gives $|r_\ell|\le1$. A common nonzero gain cancels, though a changed level can affect the preceding gate or cause clipping. The code interpolates a sufficiently strong local maximum within 65–500 Hz. Harmonics and musical tones can satisfy that test. Neither the activity gate nor periodicity identifies a speaker.

### 4.2. Whisper Base multilingual

[Alec Radford, Jong Wook Kim, Tao Xu, Greg Brockman, Christine McLeavey and Ilya Sutskever](https://arxiv.org/abs/2212.04356) developed Whisper at OpenAI. [OpenAI's Base model](https://github.com/openai/whisper) has approximately 74 million parameters. [SYSTRAN](https://huggingface.co/Systran/faster-whisper-base) converted the multilingual checkpoint to CTranslate2. The original and conversion carry MIT terms, documented in the [original license](https://raw.githubusercontent.com/openai/whisper/main/LICENSE) and the conversion card. The app retains model configuration, byte-level token vocabulary and tokenizer metadata as a compatible set. Its [native decoder](src/audio.cpp) converts returned byte-encoded pieces back to UTF-8.

Base provides a single local path for English transcription and speech translation into English. An English-only checkpoint would remove the latter capability. A larger multilingual checkpoint would require new storage and compute measurements. No recorded trial here establishes Base as the accuracy optimum. A transcription setting supplies English and the transcription task. Automatic mode detects the language on the encoded window and supplies the translation task. The same encoding serves both steps.

**Feature construction.** Let $x$ be samples scaled by $1/32768$, $w_n=(1-\cos(2\pi n/400))/2$ and $M_{mk}$ the area-normalized triangular Slaney mel filters. Lie2Me forms

$$
X_{tk}=\sum_{n=0}^{399} x_{160t+n-200} w_n e^{-2\pi i kn/400},
\qquad
L_{tm}=\log_{10}\max\left(10^{-10},\sum_{k=0}^{200}M_{mk}|X_{tk}|^2\right).
$$

The implementation reflects negative indices, fills samples beyond the end with zero and uses 80 bands for Base. For the computed columns it outputs $(\max(L_{tm},L_{\max}-8)+4)/4$ and fills the remaining columns of a 3,000-column tensor with zero. Eight decades of power correspond to $10\log_{10}(10^8)=80$ dB. The hop is 10 ms and the window 25 ms. The [OpenAI feature implementation](https://github.com/openai/whisper/blob/main/whisper/audio.py) provides the design reference. Exact padding behavior matters when comparing implementations.

For $F$ computed columns, FFT size $N$ and $S$ nonzero filter coefficients, the feature cost is $O(F(N\log N+S))$ plus allocation and padding. The subsequent fixed input length means a shorter voiced window need not produce a proportionally cheaper encoder pass. This gives a practical reason to avoid many unnecessary windows.

Given acoustic memory $H$ and prompt $c$, the autoregressive score factors as $\sum_j\log P(y_j\mid y_{<j},H,c)$. Beam width three limits the surviving partial strings. [Segment extraction](src/audio.cpp) rejects a no-speech estimate above 0.8 and a returned sequence score multiplied by $n/(n+1)$ below $-1.2$ for $n$ tokens. These are operating thresholds. A fluent translation can still omit a negation or change a name. Check recognition with a verbatim transcript and assess translation with a source-language reviewer.

## 5. Visual speech without an audio input

### 5.1. Architecture, data and conversion

[Pingchuan Ma, Alexandros Haliassos, Adriana Fernandez-Lopez, Honglie Chen, Stavros Petridis and Maja Pantic](https://arxiv.org/abs/2303.14307) developed Auto-AVSR, using automatically generated transcripts to expand speech training material. The selected `LRS3_V_WER19.1` checkpoint is the **visual-only** branch. Triantafyllos Afouras, Joon Son Chung and Andrew Zisserman describe the [LRS3-TED dataset](https://arxiv.org/abs/1809.00496). A checkpoint name does not establish a particular result in Lie2Me, nor does it describe the full training mix.

The [published visual architecture](https://arxiv.org/pdf/2303.14307) uses a spatiotemporal convolution and a modified ResNet-18 front end, followed by a Conformer. [Kaiming He, Xiangyu Zhang, Shaoqing Ren and Jian Sun](https://arxiv.org/abs/1512.03385) introduced residual image networks. [Anmol Gulati and colleagues](https://arxiv.org/abs/2005.08100) combined convolution and self-attention in the Conformer. A short convolutional receptive field captures local changes such as lip closure. Attention can use more distant frames to distinguish a transient closure from a sustained pause.

The [eschmechel export](https://huggingface.co/eschmechel/auto-avsr-lrs3-vsr-int8-onnx) provides the dynamically quantized encoder, connectionist temporal classification (CTC) projection and matching token table. That publisher identifies [Amanvir](https://huggingface.co/Amanvir/LRS3_V_WER19.1) as the source mirror. These credits distinguish distribution and conversion from the original model work by Ma and coauthors. Lie2Me takes the attention decoder from the same checkpoint lineage. The [native converter](src/attention_weights.cpp) reads the [verified 260,415,588-byte slice](include/attention_weights.hpp), stores six 12-head Transformer layers of width 768 and builds the sinusoidal positions. The [reference demo](https://huggingface.co/spaces/mpc001/auto_avsr/tree/main/pipelines/detectors/mediapipe) supplies the 68-point mean face. The catalog identifies the template's distributor. It does not establish an independent grant for use of that template outside the pack.

The [visual pipeline](src/lips.cpp) samples an $88\times88$ grayscale patch directly from the original frame, resamples accepted intervals to 25 Hz by nearest time and computes $(p/255-0.421)/0.165$. The model receives $[1,1,T,88,88]$. Native frame density, track quality and movement gates precede transcription. A 10 Hz recording resampled to 25 Hz still contains at most ten distinct source frames per original second. Interpolation cannot identify motion that happened entirely between observations. The [visual speech notes](VISUAL-SPEECH.md) give the timing and rejection rules.

For each frame of the bundled encoder, the app obtains 5,049 token log probabilities and 768 features. It exposes the latter as an additional output in the in-memory ONNX session. This reuses the expensive encoder pass for both heads. The file on disk stays unchanged. Mixing an arbitrary encoder with the decoder would be risky even for identical tensor dimensions. A permutation of the 768 feature axes, for example, preserves shape but changes the decoder's key projections unless their weights are transformed to match.

### 5.2. A bound on decoder weight error

For a nonzero output row $w$, set $M=\max_j|w_j|$, $a=127/M$ and $q_j=\mathrm{round}(a w_j)$. The converter stores signed bytes $q_j$ and the row multiplier $a$. For a zero row it uses multiplier one. Biases and normalization parameters retain floating-point values.

**Proposition 3 (one linear row).** With exact scaling and rounding to nearest, $|\hat w_j-w_j|\le M/254$ for $\hat w_j=q_j/a$. For an unchanged input $x$,

$$
|(\hat w-w)^\top x|\le (M/254)\lVert x\rVert_1 .
$$

**Proof.** The largest scaled magnitude is 127, so the quantized range suffices. Rounding introduces at most half a unit. Dividing by $a$ gives the first bound. Multiplying by $|x_j|$ and summing by the triangle inequality gives the second. A zero row is exact. $\square$

Row scaling keeps an unusually large weight in one output from setting the interval for every other output. The bound excludes floating-point scale error, activation quantization and propagation through later layers. A small perturbation can still change a nearly tied token and all subsequent text. The ONNX export uses its own quantization scheme. Applying this bound to its whole network would be unjustified.

### 5.3. Why combine two sequence scores?

[Alex Graves, Santiago Fernández, Faustino Gomez and Jürgen Schmidhuber](https://www.cs.toronto.edu/~graves/icml_2006.pdf) introduced CTC. A path $\pi$ picks one symbol at each of $T$ frames, including blank $\varnothing$. The collapse operator $\mathcal B$ merges adjacent identical symbols before removing blanks. Consequently $(a,a)$ emits one $a$, whereas $(a,\varnothing,a)$ emits two. For normalized frame distributions $p_t$ conditional on the video $X$, the CTC factorization gives

$$
P_C(y\mid X)=\sum_{\pi:\mathcal B(\pi)=y}\prod_{t=1}^{T}p_t(\pi_t).
$$

Choosing the most likely path can miss the most likely **string**. With two frames, blank probability 0.6 and $a$ probability 0.4 at each, the best path is blank–blank with mass 0.36. The three paths emitting $a$ have combined mass $0.24+0.24+0.16=0.64$. This example explains why summing alignments can help. Lie2Me deliberately abstains if greedy text is empty, so this particular case would stay blank.

**Proposition 4 (prefix evidence).** Let $b_t(u)$ and $r_t(u)$ be masses for paths collapsing exactly to $u$ by frame $t$ and ending respectively in blank or a nonblank. Set $c_t=b_t+r_t$, $b_0(\epsilon)=1$ and all other initial masses to zero. For a nonblank token $a$ define

$$
e_t(u,a)=
\begin{cases}
b_t(u),&u\text{ ends in }a,\\
c_t(u),&\text{otherwise}.
\end{cases}
$$

Then for $v=ua$,

$$
b_t(v)=c_{t-1}(v)p_t(\varnothing),\qquad
r_t(v)=\big[r_{t-1}(v)+e_{t-1}(u,a)\big]p_t(a).
$$

The probability that the final string **begins** with $ua$ equals $\sum_{t=1}^{T}e_{t-1}(u,a)p_t(a)$. The probability that it **equals** $ua$ is $c_T(ua)$.

**Proof.** A final blank preserves any path already spelling $v$. A final $a$ can extend a run already spelling $v$ or append a new symbol to $u$. In the latter case a repeated token requires separation by blank. Those alternatives are disjoint and exhaustive, proving the recursion by induction. For prefix probability, partition paths by the unique frame where $ua$ is first completed. Any suffix is allowed from then on, and its total conditional mass is one under the CTC factorization. Summing these mutually exclusive first completions gives the stated expression. $\square$

The [Lie2Me decoder](src/visual_decoder.cpp) uses these recurrences in log space with the [joint decoding approach of Takaaki Hori, Shinji Watanabe and John Hershey](https://aclanthology.org/P17-1048/). Let $P_A$ be the attention decoder product conditioned on the visual memory. It scores a completed sequence by

$$
J(y)=0.75\log P_A(y,\mathrm{EOS}\mid X)+0.25\log P_C(y\mid X).
$$

The attention term uses the token history, while CTC rewards strings with plausible visual timing. Both see the same video features, so their weighted geometric mean is a ranking rule with no independence assumption. Neither an external language service nor the audio transcript supplies a token.

**Corollary (scope of early stopping).** Replace the completed CTC term by the prefix mass and omit EOS from the attention product for a live prefix. Any completion has a CTC event contained in that prefix event and multiplies the attention product by factors at most one. The two weights are positive, giving an upper bound on any descendant's completed score. In exact arithmetic, if every surviving bound is at most the best finished score, none of those prefixes can win.

The guarantee covers only retained prefixes. The [implementation](src/visual_decoder.cpp) shortlists at most $\max(8,2B)$ likely attention tokens per parent, excludes unlikely tokens and prunes hypotheses further by score, length and beam width $B$. Defaults retain at most three live candidates for drafts and eight for final captions. Width one selects greedy decoding. The internal log-add shortcut discards the smaller term when log scores differ by more than 18. Its single-operation error is $\log(1+e^{-\Delta})<e^{-18}$ for $\Delta>18$. This local estimate gives no global optimum guarantee under pruning and rounding.

### 5.4. Sequence complexity

Write $V=5049$, $d=768$, $U$ for generated length and $K=\max(8,2B)$. The two exposed FP32 arrays take $4T(V+d)$ bytes for the bundled model. For $T=200$ that is 4,653,600 bytes before scratch memory, input and decoder state. Full self-attention in a temporal layer costs $O(Td^2+T^2d)$ with fixed feed-forward expansion. The frame projection costs $O(TdV)$.

A fixed CTC target can be scored in $O(TU)$ time by the two-ending recursion. Lie2Me retains per-frame evidence for each surviving hypothesis, $O(BT)$ values, and scores $K$ candidate extensions per parent in $O(UBKT)$ time. The implementation also scans the vocabulary and maintains a sorted shortlist, up to $O(UBVK)$ comparisons in the worst case. With cached keys and values, attention over prior tokens and visual memory costs $O(Bd(U^2+UT))$ per decoder layer, in addition to the projections and feed-forward products. These terms explain why the shorter draft beam reduces work even though both beams require the encoder.

## 6. The local estimator that has no downloaded weights

The [practice comparator](src/reference.cpp) has two parts. A linear model handles the scripted answers and is described at the end of this section. For every other label it is a participant-specific nearest-neighbor classifier in the tradition of [Thomas Cover and Peter Hart](https://doi.org/10.1109/TIT.1967.1053964). Its examples and labels come from the participant's local profile. Lie2Me defines the feature selection, session exclusions, support check and scoring rules. No pretrained deception classifier appears in the catalog. The [practice instructions](REFERENCE.md) describe collecting example windows. The participant's reported labels and the assigned scripted answer have different meanings.

The [feature extractor](src/stats.cpp) computes duration-weighted means and standard deviations over an eight-second window, subject to coverage and timing checks. Its audio features are level and threshold activity. Its facial features are smile, brow raise, brow lowering, eye closure, jaw opening, mouth motion and head turn. Shoulder tilt and torso motion can join when coverage permits. The two caption texts, pitch and seven expression logits are absent from this neighborhood search.

For a given measurement schema and label, let $p$ denote the number of features and $\mu_j,\sigma_j^2$ the training population mean and variance for coordinate $j$. Lie2Me uses

$$
d(x,z)^2=\frac1p\sum_{j=1}^p
\frac{(x_j-z_j)^2}{\max\lbrace \sigma_j^2,f_j^2,(10^{-8}|\mu_j|)^2\rbrace} .
$$

Here $f_j$ is the smallest spread worth distinguishing: 0.15 for the variability of the active flag and 0.02 for every other feature. Without it, a profile recorded in unbroken speech would reject a window for one 100 ms pause.

Fixed positive denominators turn $d$ into Euclidean distance after invertible diagonal scaling. Hence it is a metric. If a feature changes units by $x'_j=ax_j+b$ with $a\ne0$ and neither floor is active, its squared difference and variance both scale by $a^2$. Its contribution is invariant. The floor deliberately breaks that property near a constant feature so a new departure from a constant can be detected. Correlated features can still count similar evidence more than once.

The current session is excluded from its own practice profile. Training and query schemas must agree. A fifth-neighbor radius selects all observations through that distance including boundary ties within tolerance. With $m$ selected labels, the displayed fraction is $\sum_i y_i/m$ for binary $y_i$. Including ties makes the vote invariant to reordering equidistant observations for fixed distances. Near-threshold floating-point differences remain possible. A brute-force search evaluates $O(Np)$ coordinate differences for $N$ training examples with average linear-time radius selection. Testing every held-out example can require $O(N^2p)$ distance work per compatible group.

The comparator permits a label only with at least six examples of each answer, three sessions overall and two sessions for each answer, followed by usable validation. It estimates held-out votes using training-fold scales. The support limit uses a separate 95th percentile of out-of-session fifth-neighbor distances under the full profile scale. Missing or out-of-range inputs can therefore yield no score.

The scripted comparison covers pitch, loudness and share of speech, lip press, blink rate, head angles and the facial and body movements. It uses the change $\delta_j$ of each cue from the mean of earlier windows in the same session. With $z_j$ the standardized change, clipped at three and set to zero for a missing cue, $t_i=\pm1$ the answer and $c_i$ weights that give both answers the same total, it minimizes

$$
\sum_i c_i\,(t_i-w^\top z_i)^2+p\,\lVert w\rVert^2 .
$$

The penalty $p$ is the number of cues, which often exceeds the number of examples. One Cholesky factorization costs $O(Np^2+p^3)$, and validation repeats it once per session. A logistic slope fitted to held-out scores maps $w^\top z$ to a percentage with 50% at zero. The dial also needs at least six scored examples of each answer, more correct than incorrect decisions in **both** classes and a Mann–Whitney statistic two standard errors above chance. A value of 80 describes similar practice windows. It supplies no 80% probability of dishonesty.

The [baseline meter](src/game.cpp) instead ranks weighted movement and pitch departures against 50 samples of earlier behavior. A change must exceed a sample by 5% of the total cue weight to outrank it. The reference starts with ten usable seconds, grows to a minute and trails the present by up to ten seconds. A departure must last one second, or two seconds of speech for pitch. Its cues are pitch, lip press, chin raise, facial expression, blink rate, torso motion, brow lowering, head turn and hand motion, in order of weight. The weights follow the mean effect sizes in [DePaulo et al. 2003](https://doi.org/10.1037/0033-2909.129.1.74). The expression cue is $(1-p_{\rm joy}+p_{\rm anger}+p_{\rm disgust}+p_{\rm fear}+p_{\rm sadness})/2$ from the active classifier. The first four have a direction, up for the first three and less pleasant for the last, and the opposite counts a quarter as much. The same sums over voice, face and body cues alone give the three smaller readings. A face lost for up to three seconds keeps the reference. Pitch enters this comparison only with detected speech and a clipped fraction below 1%. Thus failure of the learned gate can leave the level-based audio segmenter running while withholding pitch from the baseline.

The neighborhood approach permits direct inspection of vote counts and abstention outside observed support. The linear model pools weak evidence from many cues, which five neighbors cannot do. Sparse examples and correlations within a session limit generalization.

**Identifiability limit.** Let $X$ contain every observation available to the app. Consider two possible contexts with the same observation law. The same recorded statement can be true of one external state of affairs and false of another. If truth labels are opposite for each matched observation, any binary rule $f(X)$ gives the same answer in both contexts and its two error rates sum to one. At least one error rate is at least one half. This establishes a limit in the absence of assumptions linking the statement to observed evidence. It does not estimate the error rate in a particular experiment. A separate [review by Vrij, Hartwig and Granhag](https://pubmed.ncbi.nlm.nih.gov/30609913/) assesses the empirical limitations of nonverbal cues.

## 7. Native dependencies and device selection

### 7.1. Why use four inference libraries?

| Engine and credit | Interface used | Design consequence |
| --- | --- | --- |
| Google [MediaPipe Tasks](https://github.com/google-ai-edge/mediapipe) 0.10.32, [Apache-2.0](vendor/licenses/mediapipe.txt) | [Version-specific C API](include/mp_abi.hpp) for face, pose and standalone detection | Retains task-level video tracking, geometry and bundled postprocessing. Replacing just the neural networks would also require reproducing those stages. |
| Microsoft and contributors, [ONNX Runtime](https://github.com/microsoft/onnxruntime) 1.32.0, [MIT](vendor/licenses/onnxruntime.txt) with [third-party notices](vendor/licenses/onnxruntime-ThirdPartyNotices.txt) | API 23 C/C++ bindings for Silero, MobileFaceNet and the visual encoder | Reuses published CPU graphs and exposes the intermediate visual output in memory. Operator support and tensor names constrain upgrades. |
| SYSTRAN and OpenNMT authors, [CTranslate2](https://github.com/OpenNMT/CTranslate2) 4.9.4, [MIT](vendor/licenses/ctranslate2-LICENSE) | C++ Whisper API and Transformer decoder layers | Reuses optimized generation, decoder state and quantized products. Lie2Me controls the visual prefix search. Matching C++ headers and binaries are important. |
| [ggml authors](https://github.com/ggml-org/ggml), version 1.3.0, [MIT](vendor/licenses/ggml.txt) | C++ graph construction with the ggml tensor backend API | One explicit FMAE graph supports a CPU fallback, Vulkan or Metal. This requires maintaining exact tensor layout and checking device operations. |

A single graph runtime could simplify binary deployment if each conversion reproduced preprocessing, task tracking, decoder caches and token search. The existing split preserves the published graph formats and removes Python from session inference. Its cost includes four versioned interfaces, distinct thread pools and precision differences. The [Ubuntu dependency inventory](vendor/README.md) and [Windows and Apple silicon bootstrap](packaging/INFERENCE.md) identify the platform libraries, OpenMP support, bundled headers and shader build dependencies. The Vulkan build includes Google Shaderc and Khronos glslang, SPIRV-Tools and SPIRV-Headers. Their [separate notices](vendor/licenses) remain relevant to redistribution.

The [native build](CMakeLists.txt) connects the models to FFmpeg for demultiplexing, decoding, pixel conversion and resampling. JPEG supports image handling. [Niels Lohmann's JSON library](https://github.com/nlohmann/json) 3.11.3 handles structured data under its [MIT notice](vendor/licenses/nlohmann.txt). OpenSSL supplies digest functions. The Ubuntu frontend uses GLib/GIO, GTK 3 and WebKitGTK, with libudev for device discovery. The Windows x64 and Apple M-series frontend uses Qt 6 Widgets, WebEngine and WebChannel. The UI browser engine is separate from native inference. Review the actual linked builds when distributing, especially [FFmpeg's optional GPL components](https://ffmpeg.org/legal.html), [Qt module terms](https://www.qt.io/development/open-source-lgpl-obligations), [OpenSSL version-specific licenses](https://openssl-library.org/source/license/index.html) and the selected [JPEG implementation](https://libjpeg-turbo.org/About/License). The model table confers no blanket license on the desktop package.

### 7.2. What the graphics selector changes

[Processor policy](include/processor.hpp) stores a device class. [FMAE](src/fmae.cpp) tries discrete then integrated graphics in Automatic. An explicit class restricts the GPU search to that class. A CPU fallback remains available. Ubuntu and Windows use Vulkan. Apple M-series Metal devices count as integrated. For GPU initialization Lie2Me requires reported available memory of at least $1{,}213{,}235{,}228+384\times2^{20}=1{,}615{,}888{,}412$ bytes. It checks operations and tries allocations. Passing the initial memory check cannot guarantee successful execution. [MobileFaceNet](src/expression.cpp) can take over when FMAE fails.

[Whisper](src/audio.cpp) tries FP16 on an eligible CUDA device for Automatic or Discrete on Ubuntu and Windows, subject to driver and cuBLAS availability. On Apple M-series it tries Metal Performance Shaders for Automatic or Integrated. Otherwise it prefers CPU INT8 when supported and uses FP32 as the alternative. A GPU decoding exception triggers one CPU retry on the same window and subsequent CPU use. The remaining models use CPU paths. Thus selecting Integrated on a Windows laptop can route FMAE to Vulkan while leaving transcription on the CPU. Report the actual backend fields alongside the preference. A device discovered during setup may lack sufficient resources during a session.

## 8. Measurements and interpretation

### 8.1. Local expression timing experiment

**Question.** Can the computation for one aligned expression crop fit within the nominal 120 ms sampling interval on the available hardware?

The experiment used the existing v0.1.1 Release `slcore` build during preparation of this v0.1.2 paper. The host ran Ubuntu 26.04.1 x86-64 with GCC 15.2.0, an Intel Core i9-13900H, Intel Iris Xe graphics and an NVIDIA GeForce RTX 3050 4 GB Laptop GPU. Each trial timed [`ExpressionModel::process`](src/expression.cpp) synchronously on one fixed synthetic image with valid anchors from the [model test](tests/test_fmae.cpp). It included alignment, normalization, prediction, returned scores and filtering. It excluded model construction, media decoding, face detection, worker scheduling, rendering and the other analysis paths. Each run checked the requested device and rejected missing results or a silent model fallback.

Two fresh processes per condition ran in forward and reverse order. Each discarded three warm-up calls and contributed 20 measurements. The median averages sorted positions 20 and 21 across the 40 timed calls. The empirical 95th percentile uses position $\lceil0.95\cdot40\rceil=38$, counting from one.

| Model and actual device | Run 1 median, ms | Run 2 median, ms | Pooled median, ms | Pooled 95th percentile, ms |
| --- | ---: | ---: | ---: | ---: |
| MobileFaceNet, CPU | 9.36 | 9.78 | 9.49 | 10.02 |
| FMAE, RTX 3050 Vulkan | 51.34 | 51.67 | 51.63 | 52.85 |
| FMAE, Iris Xe Vulkan | 251.69 | 291.25 | 271.96 | 474.42 |
| FMAE, CPU | 651.27 | 617.11 | 629.98 | 894.81 |

A serial worker taking a constant $s$ seconds per update can finish at most $\lfloor t/s\rfloor$ updates in $t$ seconds from idle. If requests arrive every $h$ seconds and $s>h$, retaining every request would produce a growing queue. This explains the single replaceable waiting crop. The table shows why that policy matters on this laptop. A median is neither a constant service time nor a guarantee of live responsiveness. The repeated observations share processes, clocks, cooling and background activity. They are descriptive measurements on one host. They provide no cross-platform speed estimate, no facial ground truth and no evidence of an accuracy difference.

<details>
<summary>Reproduce the synchronous timing experiment on the Ubuntu development build</summary>

After a Release build, save this as `build/time-expression.cpp`. The input is a constant RGB image. No recording, camera or network access is needed.

```cpp
#include "expression.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace sl;

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::string mode(argv[1]);
    bool large = mode != "mobile";
    ExpressionModel model("models/expression.onnx");
    if (large) {
        auto p = parseProcessor(mode).value();
        auto device = model.useFmae("models/fmae-rafdb.bin", false, p);
        std::cerr << mode << " " << device.name << '\n';
        if (device.processor != p) throw std::runtime_error("Device unavailable");
    }
    Frame frame{256, 256, std::vector<uint8_t>(256*256*3, 112), 0., .16};
    ExpressionModel::Anchors points{{{88,101},{168,101},{128,141},{96,181},{160,181}}};
    for (int i = -3; i < 20; ++i) {
        frame.t += .16;
        auto start = std::chrono::steady_clock::now();
        auto scores = model.process(frame, points);
        auto elapsed = std::chrono::steady_clock::now() - start;
        double ms = std::chrono::duration<double, std::milli>(elapsed).count();
        if (!scores || large != model.usingFmae()) throw std::runtime_error("Invalid result");
        if (i >= 0) std::cout << mode << " " << i << " " << ms << '\n';
    }
}
```

Run from the repository root. A machine missing either GPU class will stop at the corresponding condition. Omit unavailable classes in both passes and record the changed order.

```bash
c++ -std=c++20 -DNDEBUG -O3 -Iinclude -Ivendor/include \
  build/time-expression.cpp build/libslcore.a -Lvendor/lib \
  -Wl,-rpath,"$PWD/vendor/lib" -lggml -lggml-base -lonnxruntime \
  -ldl -lpthread -o build/time-expression
for mode in mobile discrete integrated cpu cpu integrated discrete mobile
do
  build/time-expression "$mode" || break
done > build/time-expression.txt
```

Each output row gives the mode, zero-based index in that run and elapsed milliseconds. Check that 40 readings exist per tested condition before computing the pooled statistics.

</details>

### 8.2. Evidence for joint visual decoding

The [historical project experiments](PERFORMANCE.md) compared width-four CTC search with width-eight joint decoding before the v0.1.x naming change. Word error rate is total substitutions, deletions and insertions divided by the number of reference words. An abstention on an available positive example counts the missing words as deletions.

| Evaluation | Reference words | CTC errors | Joint errors | Absolute WER reduction |
| --- | ---: | ---: | ---: | ---: |
| 1,081 prealigned LRS3 clips | 7,955 | 2,478 | 2,106 | 4.68 percentage points |
| 154 complete CREMA-D videos | 858 | 153 | 107 | 5.36 percentage points |

On prealigned inputs, $(2478-2106)/7955=0.04676$ approximately, while the relative error reduction is $372/2478\approx15.0$%. The first calculation divides by words, the second by previous errors. The project reports a paired bootstrap interval of 3.81 to 5.56 percentage points over clips for the former difference. On complete videos it reports 3.23 to 7.99 points over speakers. The historical comparison also reports 133 prealigned clips that worsened and three complete videos with no joint caption.

These evaluations support the combined decoding configuration on the recorded samples. They do not isolate the effect of adding attention while keeping beam width fixed. The prealigned test bypasses face acquisition and quality rejection. The full videos contain short repeated acted prompts. The [accuracy and testing paper](05-Accuracy-and-Testing.md) and [benchmark guide](BENCHMARK.md) describe stronger controls and independent evaluation.

## 9. Conclusions and open tests

The strongest reason to keep both expression paths is a measured difference in compute cost combined with a shared label interface. A prospective study should score both on the same held-out participants, reporting classwise recall, calibration, valid coverage and display delay. A paired comparison against a simpler energy gate should count both missed utterances and false words per silent minute. The visual decoder should be compared with CTC at matched beam widths, including speech-free motion, profile views and unfamiliar speakers. Repeating those tests on each target OS would separate model effects from device scheduling and numeric variation.

The [user guide](04-User-Guide.md) gives operating instructions. The [clinical interpretation guide](03-Medical-Point-of-View.md) examines the gap between an observable signal and a clinical inference.

The mathematical results concern alignment, normalization, bounded rounding error, prefix search and local comparison under stated assumptions. The measurements concern particular software configurations and samples. An inference about a person's intentions would require a separate observation model, independent evidence and validation that these experiments do not provide.
