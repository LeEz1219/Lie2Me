# 05 · Accuracy and testing

**Lie2Me v0.1.2 | Methods, measured results and limits**

The strongest measured improvement is in **English lip reading**. On the same 1,081 sets of mouth images, a joint decoder made 372 fewer word errors than the previous beam search. On 154 full videos it made 46 fewer. The tests also found regressions, three missing transcripts and a change that failed on additional speakers. Those failures help decide what to test next.

Three questions require different evidence.

1. **Does the software compute the stated quantity?** Reference calculations, exact algorithms and small exhaustive tests can answer this for well-defined inputs.
2. **How accurately does the output describe an observation?** This requires independent references, including occasions when the app returned nothing.
3. **What can the observation imply?** A blink timestamp can be checked against video. A self-report can be compared with a participant's earlier answers. Neither supplies ground truth for a person's intentions.

Sections 1 and 2 separate measurements already made from tests still needed. Sections 3 and 4 specify a repeatable improvement process and prove what it can optimize. Section 5 gives runnable checks.

## 1. What improved, and how strong is the evidence?

### Historical visual speech comparison

These are [recorded development experiments](PERFORMANCE.md) from before the v0.1.x naming change. The older report uses build labels 0.3.0 and 0.4.0. **These figures do not measure a change from v0.1.1 to v0.1.2.** The [visual encoder](VISUAL-SPEECH.md) supplies both frame scores and features to the [decoder](src/visual_decoder.cpp). Sharing an encoder pass lets attention use sentence context while connectionist temporal classification (CTC) constrains token order and timing. This follows the general approach of [Graves et al.](https://www.cs.toronto.edu/~graves/icml_2006.pdf), [Hori et al.](https://aclanthology.org/P17-1048/) and [Ma et al.](https://arxiv.org/abs/2303.14307). The results below belong to Lie2Me's tests.

| Evaluation | Clips | Reference words | Edits, CTC width 4 → joint width 8 | Word error rate | Exact clips |
| --- | ---: | ---: | ---: | ---: | ---: |
| LRS3 aligned crops | 1,081 | 7,955 | 2,478 → 2,106 | 31.15% → 26.47% | 273 → 406 |
| CREMA-D neutral videos | 94 | 523 | 60 → 39 | 11.47% → 7.46% | 55 → 68 |
| CREMA-D expressive videos | 60 | 335 | 93 → 68 | 27.76% → 20.30% | 19 → 30 |
| **CREMA-D total** | **154** | **858** | **153 → 107** | **17.83% → 12.47%** | **74 → 98** |

**Aligned mouths.** [LRS3](https://arxiv.org/abs/1809.00496) supplied 1,321 clips in the selected shards. Local development used the first 240 rows. All three decoders saw the same remaining crops. Greedy CTC made 2,490 edits. Joint decoding therefore achieved the **lowest observed aggregate WER among those three configurations**. Against width four it improved 335 clips, worsened 133 and tied 613. The absolute gain was $100(2478-2106)/7955=4.68$ percentage points. Relative error reduction was $372/2478=15.0$%. The reported paired 95% bootstrap interval for the absolute gain was 3.81–5.56 points across 10,000 clip resamples. Shared speakers could narrow that interval artificially. Speaker separation and pretraining overlap remain unverified. This comparison bypasses face detection, alignment and live scheduling.

**Full videos.** The [CREMA-D](https://pubmed.ncbi.nlm.nih.gov/25653738/) comparison excluded four development actors and included 20 evaluation actors. Picture-only, unpaced processing exercised tracking, alignment, gating and decoding. Errors fell by 5.36 points, or 30.1% relatively. Resampling speakers in pairs across versions gave a 95% interval of 3.23–7.99 points in 10,000 draws. Fifteen actors improved, two regressed and three tied. The new version returned words on 151/154 videos. All three abstentions occurred on expressive clips and counted as deletions. The expressive subset had higher error, but the two subsets also used different actors. A causal test of delivery would cross the same actors and prompts with both conditions. Twelve repeated acted prompts leave spontaneous speech an open question.

**A failed optimization.** On eight longer recordings joined by speaker, adjusting phrase boundaries using pixel motion reduced errors from 46 to 40 with tracking enabled. On eight additional speakers it increased errors from 40 to 42. The tracker kept its prior pause rule. Pixel search remains confined to the independent face detector. The joined clips reuse material and must stay out of pooled totals.

**Time and coverage.** On the historical Ubuntu i9-13900H CPU workload, the median of four alternating offline runs per build fell from 5.07 to 3.93 seconds with all tracks enabled. Aggregate CPU time rose from 11.72 to 14.34 seconds. Parallel work reduced user wait at a higher compute cost. On one overloaded recording, file replay restored 278/281 processed frames to 281/281 while both passes made two errors in 22 words. Better coverage can leave WER unchanged. Across the 154 videos the two versions produced the same 92 movement events. Their agreement checks consistency. Without human annotations, precision and recall remain unknown.

### Additional checks made while preparing this chapter

The following checks used the existing **v0.1.1 Ubuntu 26.04.1 build**. They establish a reproducible baseline for subsequent runs. The native tools and models are identified in section 5.

| Check | Observed result | Defensible conclusion |
| --- | --- | --- |
| Exhaustive small event assignments | 3,675/3,675 agreed on counts and matched mean error | The optimized matcher agreed with unrestricted recursive enumeration on this grid, including ties and duplicate times. |
| Exhaustive short transcripts | 210/210 agreed on edits, WER, status and exit behavior | The scorer implements the tested edit and abstention rules on a two-word alphabet. |
| Synthetic English through the audio pipeline | 2 errors in 104 words, 1.92% WER | Four clean sentences spoken by one synthetic voice exercised speech detection and automatic language mode. Accents, microphone noise and translation quality remain unmeasured. |
| FMAE processor routing and reference logits | Automatic and Discrete chose the NVIDIA RTX 3050 Laptop GPU, Integrated chose Intel Iris Xe, CPU chose Intel i9-13900H. Assertions passed. | Two synthetic tensors agreed with independent FP32 reference values within the test tolerances. This checks numerical fidelity and routing on one hybrid machine. |

### Native build evidence

These results cover v0.1.1 during preparation of v0.1.2. Both cloud environments used the complete set of 15 files. On Apple silicon all nine suites passed and the staged application completed its synthetic video launch check. The Metal device was virtual. On Windows x64 compilation and linking completed. The first full Windows run hit a 120-second expression test limit. On a second host the expression suite took 317.85 seconds and passed its reference comparisons. All four preferences resolved to an AMD EPYC CPU. A separate test stopped at the 30-second deadline for an asynchronous model operation. Windows FFmpeg lacked the optional speech synthesis filter, so the synthesized phrase recognition check was skipped.

**Windows source build after the fix.** A Windows Server 2022 x64 runner with MSVC 19.44 and Qt 6.10.2 verified all 15 model files. All nine CTest suites passed in 95.98 seconds with no reported skips. The expression suite ran all eight reference comparisons on the AVX2 CPU backend in 52.83 seconds. The model suite took 28.83 seconds. The earlier runner used a different CPU, so the timings do not isolate the effect of AVX2.

The installed desktop passed all 25 UI checks with a three-second generated video. Both speech modes passed the [keyword checks](tests/test_audio.cpp) on the fixed synthetic clip. English mode transcribed “jump” for “jumps.” This test checks that speech recognition works and does not measure word error rate.

**Ubuntu run of the current source.** On 28 December 2026 all ten CTest suites passed on Ubuntu 26.04.1 with GCC 15.2.0 and the complete set of 15 model files, in a four-CPU cloud container without a GPU. The desktop passed its interface test on a virtual display with the sample recording. A 37-second video played through a live session showed readings for voice, face and body.

**Windows and Mac runs of the current source.** Also on 28 December, the [hosted runs](06-Build-and-Compile-Guide.md#6-check-the-hosted-runs) built this source on Windows Server 2022 x64 with MSVC 19.44 and on Apple silicon with macOS 26 and Xcode 26.6, both with Qt 6.10.2. Each passed all nine suites with ten model files, everything except English lip reading. The installed desktop passed all 25 interface checks with a three-second generated video. Expression analysis used the CPU on both. The first Mac run crashed in the model suite. A background check of the model files could outlive the state it reads if the app closed right after opening. That is fixed.

The existing v0.1.2 ZIP predates these changes. Camera and microphone capture and Windows GPU acceleration still require hardware checks. See the [build guide](06-Build-and-Compile-Guide.md) to reproduce the automated checks.

## 2. What to measure for each function

The following plan distinguishes the current computations from **proposed validation on new recordings**. Many measures require external annotations or a test build with additional logging. Reports alone cannot reconstruct rejected images, pre-filter logits or every device transition.

### Input, scheduling and model selection

- **Capture and clocks.** Test [files](src/media.cpp), [Linux cameras](src/camera.cpp) and [Qt capture](src/camera_qt.cpp) with a timestamped frame counter, simultaneous flash and click, known channel layout and a long steady clock. Measure missing or repeated frames, signed audio–video offset at both ends, drift per minute and time to first usable sample. Exercise rotated and variable-rate files, device removal, duplicate names, permission denial, stop and restart. A growing offset suggests drift. A constant shift suggests an origin or buffering error.
- **Queues.** Compare unpaced files, playback with repair disabled, playback with repair and a physical camera under the same controlled load. Inject short and sustained stalls around the 140 ms tracking queue allowance and 240 ms lip alignment wait. Record peak queue depth, input gaps, skew, drop counts, delayed alignments, pose freshness, completion time and replay status. Lost live frames cannot be recovered. Historical repeated playback yielded two different final transcripts on one mixed input, so repeat paced trials and retain each outcome.
- **Processor selection.** Cross Automatic, Integrated, Discrete and CPU with available hardware on Ubuntu, Windows and Apple M-series. Test absent adapters and initialization failures. [FMAE](src/fmae.cpp) can use Vulkan or Apple Metal. [Whisper](src/audio.cpp) can use compatible NVIDIA CUDA in Automatic or Discrete mode on Ubuntu and Windows, or MPS in Automatic or Integrated mode on Apple silicon. Tracking, visual speech and MobileFaceNet use CPU paths. Check `processor_preference`, `expression_processor`, `expression_device_name`, `audio_device`, warnings and model states in the [session report](src/session.cpp). Distinguish CPU fallback from a classifier change to MobileFaceNet. A mixed run cannot establish a single backend's accuracy.
- **Model setup.** In an isolated directory, compare installed sizes and digests against [models.tsv](models.tsv). Try an interrupted transfer, corrupt payload, missing optional weights, an offline restart and repair. Verify the active model after restart and preserve existing good assets. A matching digest establishes file identity against the manifest. Accuracy requires a separately labeled test.

### Speech and captions

**Word error rate.** For each requested track, sort segments by start time and compare the complete text with a verbatim reference. The [normalizer](include/lips_benchmark.hpp) applies Unicode NFKC and case folding, removes straight and curly apostrophes and separates words at other punctuation. Digits remain distinct from number words. For substitutions $S$, deletions $D$, insertions $I$ and reference length $R$,

$$
\mathrm{WER}=\frac{\sum_i(S_i+D_i+I_i)}{\sum_i R_i}.
$$

Sum counts before dividing. Insertions can push WER above 100%. Report clip exact-match rate too. `decoded` means at least one word survived. `abstained` contributes $R_i$ deletions. `unavailable` has no WER. Show the number and causes of unavailable runs, compare on the common available set, and separately count failures against an all-input service target. On true negatives use false words per minute and observed time. A muted video with a talking face is a positive lip-reading case.

**Audio.** [Speech detection](AUDIO.md) uses 16 kHz mono audio, Silero and a fallback level gate. The 400 ms lead-in, half-second quiet rule and low-energy split near 12 seconds address clipped words. Test brief utterances, pauses around each boundary, gaps over 25 ms, cross-talk, music and measured noise levels. Compare missed speech seconds, false speech seconds, endpoint errors and WER with and without each gate. Check level against known RMS dBFS, clipping against injected saturated samples and pitch on voiced intervals against a reference $f$ using median absolute cents $1200|\log_2(\hat f/f)|$. Report octave errors and voicing misses separately. A periodic tone can produce pitch without speech.

**Language.** Compare direct English mode and automatic mode on matched English inputs. For [Whisper](https://proceedings.mlr.press/v202/radford23a.html) translation, score source-language identification separately. Have independent bilingual reviewers mark omissions, changed negation, numbers and names in context, resolve disagreements and report serious errors per 100 utterances by language. Multiple English renderings can be correct, so a single translation WER can penalize valid paraphrases. See [Freitag et al.](https://aclanthology.org/2021.tacl-1.87/).

**Visual speech.** [Mouth alignment and decoding](src/lips.cpp) use a 25 Hz stream and 88 × 88 inputs. Repeat each evaluation on aligned crops, full video, then paced capture. At fixed images remove or replace the audio and verify picture-only outputs offline. Cross pose, blur, lighting, speech rate, occlusion and mouth size. Include chewing, still faces and multiple people as controls. If aligned WER is stable while full-video WER deteriorates, investigate tracking, timing and rejection before changing the language decoder.

**Live quality.** Score `live_tracks` and `tracks` separately. The live summary uses the last provisional text per span, falling back to final text. Review `caption_history` for earlier revisions and disappearing words. Report p50 and p95 delay from span end for decoder availability and actual display separately. Display timing needs desktop paint acknowledgements. Count missing captions alongside latency since only emitted captions can be fast.

### Visible signals, expression and events

[Vision](src/vision.cpp) separates face, mouth, eye and pose eligibility. It uses checks for ambiguity, hand occlusion and camera motion. Under load it can use a recent pose for vetoes while withholding new pose measurements. Test one face, a second entrant, partial occlusion, sudden cuts, camera pans and recovery. Track identity switches and time to reacquire. Measure landmark error divided by annotated eye or shoulder span, circular angular error for head direction and signed bias of motion amplitudes. For relative blendshape scores, compare with blinded ordinal ratings of the visible movement. A coefficient of 0.7 need not mean 70% muscle activation.

For each signal compare `face_fraction` or its counterpart over processed frames with `face_input_fraction` or its counterpart over all decoded frames. A high first ratio with a low second ratio suggests processing losses. Check `observed_seconds` and `skip_counts`. Recompute [duration-weighted summaries](src/stats.cpp) as $\sum w_i x_i/\sum w_i$ over valid intervals using the implementation's gap limits. An empty denominator means missing data. Reused scores increase displayed duration without adding independent measurements.

[Expression scoring](src/expression.cpp) maps two classifiers into seven common categories. A 120 ms minimum sample interval (up to 960 ms in a CPU recovery pass) and 180 ms exponential smoothing trade temporal resolution for stability. During paced FMAE execution only the latest waiting crop survives. Results older than 1.5 seconds are withheld. Compare each classifier separately on the same valid faces. Record macro F1, per-class recall, the confusion matrix, abstention, score age and onset delay against independent visible-category ratings. Include uncertain and out-of-set cases. Test the separate `facial_tension` signal against the smoothed geometric mean of brow lowering and lip pressing. Its two component movements can have many causes. [Aviezer et al.](https://pubmed.ncbi.nlm.nih.gov/23197536/) illustrate the role of context in interpreting faces.

**Events.** Two reviewers should mark all occurrences of each chosen label independently, using the peak for a brief movement and the dwell threshold for a held movement. Measure reviewer agreement before adjudication. Fix the tolerance first. For $P$ predictions, $A$ annotations, $M$ matched pairs, sum of absolute matched errors $C$ and recording duration $T$ seconds,

$$
\mathrm{precision}=M/P,\quad \mathrm{recall}=M/A,\quad
F_1=2M/(P+A),\quad \mathrm{MAE}=C/M,\quad
\mathrm{false\ alarms/min}=60(P-M)/T.
$$

Undefined ratios are `null`. Report per-label and pooled counts. For example, 8 predictions, 10 annotations and 6 matches give 75% precision, 60% recall and 66.7% F1. A low timing error can coexist with four missed events. Repeat at a stricter tolerance as a sensitivity check. A sharp recall drop suggests timing or annotation differences.

### Baseline, Practice Lab and scripted comparison

**Baseline change** in [game.cpp](src/game.cpp) uses 50 smoothed samples per usable signal. They cover the first ten seconds of observed time, then up to a minute that trails the present by at most ten seconds. Lip press, brow lowering, blink rate, facial expression, chin raise, head turn, hand and torso motion and voiced pitch can become ready at different times. For the current usable set, let $W$ be total cue weight, $m$ the weighted sum of absolute scaled departures from the reference means, each taken as its smallest value on one side over the last second (two seconds of speech for pitch), and $b_j$ the sum of unheld departures for reference index $j$. The rank is

$$
\frac{100}{50}\sum_{j=1}^{50}\mathbf{1}[b_j+0.05W \lt m].
$$

A constant trace gives zero. Missing or stale observations can suspend scoring. Test jitter just inside and outside the margin, upward and downward changes, a switched participant, long gaps and changes in which signals qualify. Estimate false excursions per quiet minute and recovery time after a standardized movement. Adjacent smoothed samples are correlated. A rank of 90 means 45 reference values cleared the comparison margin, with no implication of a 90% probability of deception.

The cue weights follow the mean effect sizes in [DePaulo et al. 2003](https://doi.org/10.1037/0033-2909.129.1.74). A drop in pitch, lip press or chin height, or a more pleasant face, is multiplied by a quarter in both $m$ and $b_j$. The margin $0.05W$ keeps a cue with a small weight from filling the dial while the others are still. The same formula over the voice, face or body cues gives the three smaller readings. [PERFORMANCE.md](PERFORMANCE.md#voice-face-and-body-together) has the measurements. A face lost for up to three seconds keeps the baseline.

**Practice Lab** uses [participant-specific examples](REFERENCE.md) from eight-second windows. Only matching feature sets compete. Missing labels are omitted. The feature vector excludes expression categories and facial tension. Each label needs at least six examples per answer, three sessions overall and two sessions per answer. [Reference code](src/reference.cpp) freezes the profile for the capture and excludes the current session. It scales differences by training standard deviations with floors, computes root-mean-square standardized distance and takes five nearest examples including all boundary ties.

Hold out a whole session at a time. Fit the scale on remaining sessions and predict yes only on a strict majority. Report the tie count, both class recalls and **balanced accuracy** $({\rm TPR}+{\rm TNR})/2$. A constant prediction scores 50% with both classes represented. The validation counts precede live range rejection. The support radius uses the 95th percentile of fifth-neighbor distances outside each example's session with the full historical scale. This is a heuristic. Measure future acceptance and error among accepted windows separately. A 95th percentile gives no guaranteed 95% future coverage.

**Scripted lie match** uses a [linear model](02-Source-Models.md#6-the-local-estimator-that-has-no-downloaded-weights) on changes from the session norm instead of neighbors. It also needs at least six held-out examples per answer, more correct than incorrect for each and a held-out Mann–Whitney statistic two standard errors above chance. Check the calibration with a Brier score and by counting how often windows at 80% or above were scripted false. Check the gate with shuffled answers. The baseline rank is not saved in the final report. Randomize true and scripted false order, balance prompt difficulty, hold out dates and prompts, and compare against a prompt-only predictor. A camera or room predicting the assigned answer is a confound. Even perfect prediction of an assigned exercise does not validate spontaneous deception detection.

**Exports.** Independently reconcile [report JSON, HTML, CSV and SRT](src/export.cpp) with known timed cues and gaps. Check chronological order, millisecond rounding, final captions only in subtitles, distinct audio and lip tracks, missing cells, escaping, cancellation and interrupted writes. Compare the desktop's visible running values at the same media times. A value absent from the export needs a live test.

## 3. A recursive improvement protocol

This is a **proposed experimental procedure**. The desktop does not silently retrain from its users. Keep private profiles, annotations and source recordings local, access-controlled and separate from the public source tree.

1. **Define the decision before testing.** Fix the intended population, failure cost, primary measure and minimum useful improvement. Declare limits on coverage loss, false positives, p95 latency, memory and subgroup regressions. For example, an experiment might require a WER gain above one percentage point and no more than one point of coverage loss. These illustrative limits require a product decision.
2. **Freeze the split.** Allocate independent people to development, calibration and a sealed final study. Keep related clips, augmented copies and repeated takes together. For one-person practice, split by recording session and chronology. Never scatter overlapping windows across folds. Reserve unseen prompts and devices for stress tests. Audit duplicate files and upstream training overlap. Record unknown overlap explicitly.
3. **Recurse on the failing component.** Reproduce a failure with fixed inputs. Compare capture against timestamps, tracking against landmarks, aligned crops against full video, and decoder tokens against references. Bisect a failing recording with the necessary preceding context and following lookahead. Recurse on a half only if it reproduces the same failure. Otherwise retain the parent interval and test the seam, shared state or scheduling. Preserve the full recording as a regression test. A single localized failure takes $O(\log F)$ bisections for $F$ frames and $O(F)$ total replayed frames with bounded context and one surviving branch. If both halves need inspection, a full tree costs $O(F\log F)$ replayed frames plus setup costs. Resetting the baseline can change the failure itself.
4. **Fit and compare inside development.** In each outer grouped fold, use only the remaining groups for inner fitting, calibration and selection. Evaluate the resulting procedure on the outer fold once. Compare one change at a time, then test combinations for interactions. Retain the incumbent, a simpler baseline and negative controls. Reusing validation errors to make decisions biases apparent performance, as analyzed by [Cawley and Talbot](https://jmlr.org/papers/v11/cawley10a.html).
5. **Repeat under a fixed budget.** Feed failures back into step 3 on development data. Stop at a declared number of rounds or when no feasible change improves the development objective. Freeze the selected code, fit its calibration on the reserved calibration data and lock all parameters. Keep timing runs independent of diagnostic instrumentation.
6. **Evaluate once and decide.** Compare the frozen candidate and incumbent on the same sealed recordings. With positive gain defined as incumbent error minus candidate error, require the lower confidence limit to exceed the chosen improvement margin and all guardrails to hold. An interval crossing zero is inconclusive. Report rejected configurations, failure counts, denominators and subgroup sizes. A change prompted by final results requires a new independent confirmation set.

**Uncertainty.** Draw whole speakers with replacement, keeping both predictions, all their clips and references together. Recompute both ratios of summed counts on each draw, then their difference. Record the seed, number of draws and quantile rule. With 10,000 draws, report the 2.5th and 97.5th percentiles and the number of undefined draws. For participant-specific work, use independent sessions if defensible. Include leave-one-speaker-out sensitivity for small samples. [Liu and Peng](https://arxiv.org/abs/1912.09508) discuss dependence in speech tests. Bootstrap resampling cannot create speaker diversity or repair leakage.

## 4. What can be proved optimal?

### Exact transcript scoring

Let $D(i,j)$ be the least unit-cost edit count aligning the first $i$ reference words and $j$ hypothesis words. Initialize $D(i,0)=i$ and $D(0,j)=j$. The [implemented recurrence](include/lips_benchmark.hpp) is

$$
D(i,j)=\min\lbrace D(i-1,j)+1,\ D(i,j-1)+1,\ D(i-1,j-1)+\mathbf{1}[r_i\ne h_j]\rbrace.
$$

**Proof.** An optimal alignment ends with a deletion, insertion, or aligned pair. Removing that operation must leave an optimal smaller alignment, since a cheaper prefix would improve the original. Conversely each candidate appends a legal operation to an optimal prefix. Induction on $i+j$ proves equality. The [Wagner–Fischer algorithm](https://computingbiology.github.io/docs/wagner1974.pdf) takes $O((R+1)(H+1))$ time for lengths $R,H$ assuming constant-cost word comparison. Keeping the shorter dimension in one row needs $O(1+\min(R,H))$ auxiliary space. Exact word alignment gives no measure of translation equivalence.

### Exact event assignment

The [event evaluator](tools/evaluate_events.cpp) maximizes match count first and minimizes total absolute error second, within each label and an inclusive tolerance $\tau$ with a $10^{-9}$ second numerical allowance. This maximizes F1 for fixed nonempty totals and minimizes matched MAE among maximum-cardinality assignments with at least one match.

**Proof.** Sort predictions $p\le p'$ and annotations $a\le a'$. If crossed pairs $(p,a')$ and $(p',a)$ meet the tolerance, the ordered pairs also meet it. For instance $p\ge a'-\tau\ge a-\tau$ and $p\le p'\le a+\tau$, with the same argument for $p'$. Since $x\mapsto |x-a|-|x-a'|$ is nondecreasing,

$$
|p-a|+|p'-a'|\le |p-a'|+|p'-a|.
$$

Uncrossing inversions preserves count and never increases cost. Some optimum therefore uses increasing indices. For each annotation the algorithm visits eligible prediction indices $j$ in descending order. A Fenwick tree returns the lexicographically greatest pair $(M,-C)$ over indices strictly smaller than $j$. Adding $(1,-|p_j-a|)$ gives the best ordered solution ending here. Descending updates cannot reuse the current annotation. Keeping earlier entries also permits skipping it. Induction over annotations proves the final prefix maximum is optimal.

For $E$ eligible pairs the per-label time including sorting is $O(P\log(P+1)+A\log(A+1)+(A+E)\log(P+2))$, with $O(P+A)$ storage. Sparse timing windows favor this algorithm. When every pair qualifies, a dense $O(PA)$ dynamic program can be faster. Optimal assignment and fastest implementation are different claims.

### A safe bound for visual search

For a token prefix $u$, let $A(u)$ be the product of normalized attention probabilities and $C(u)$ the total CTC probability of paths whose collapsed output begins with $u$. Every completion $y$ has $A(y)\le A(u)$ including its end token, and its exact CTC mass is at most $C(u)$ by set inclusion. Thus

$$
0.75\log A(y)+0.25\log P_{\rm CTC}(y)
\ \le\ 0.75\log A(u)+0.25\log C(u).
$$

With exact arithmetic and no length bonus, a prefix whose bound cannot exceed the best completed score cannot improve that score. The [implementation](src/visual_decoder.cpp) partitions extensions by the frame that first emits the added token. Repeating the previous token requires a preceding blank. [Small path tests](tests/test_lips.cpp) check these sums. Shortlists, finite beams, score and length cutoffs, a blank veto and floating-point approximations still limit search. The proof only bounds the branches considered. A globally maximal model score would itself need testing against WER.

With $T$ frames, vocabulary $V$, width $B$, shortlist $K=\max(8,2B)$ and $L$ search steps, a conservative bound for search bookkeeping is $O(LB(VK+KT+K\log(B+1)+T+L))$. The terms cover sorted shortlist insertion, frame scans, partial selection, retained prefix updates and token copying. Add the encoder and neural decoder costs separately. Wider beams increase work even with shared features.

### Numerical fidelity and probability calibration

**Winner stability.** Suppose each raw logit changes by at most $\epsilon$. A top-two gap $g$ can shrink by at most $2\epsilon$, since the winner can drop by $\epsilon$ while a competitor rises by $\epsilon$. Thus $g>2\epsilon$ preserves the winner. The [FMAE test](tests/test_fmae.cpp) compares zero and sinusoidal input tensors against independent FP32 values. Their reference gaps are 0.392318 and 1.048591, both above twice the largest allowed deviation of 0.02 on GPU. The CPU tolerance is 0.001. This proves stability for the passing fixtures. Near-ties on real faces require separate checks.

**Proposed calibration.** Collect raw logits $z_i$ before smoothing and independently annotated visible categories $y_i$ in an instrumented build. For one fixed classifier choose inverse temperature $\beta\in[b_0,b_1]$, $0<b_0<b_1$, to minimize mean log loss on $N$ calibration samples. Define $p_i=\mathrm{softmax}(\beta z_i)$. [Guo et al.](https://proceedings.mlr.press/v70/guo17a.html) investigate this family.

$$
\ell(\beta)=\frac{1}{N}\sum_i\left(\log\sum_c e^{\beta z_{ic}}-\beta z_{i y_i}\right),\qquad
\ell''(\beta)=\frac{1}{N}\sum_i\mathrm{Var}_{c\sim p_i}(z_{ic})\ge0.
$$

**Proof.** Differentiating log-sum-exp gives the expected logit. Differentiating again gives the second moment minus the squared mean. Convexity makes a left endpoint with nonnegative derivative or a right endpoint with nonpositive derivative optimal. Otherwise bisect the derivative's sign change. After $k$ iterations some minimizer lies in an interval of width $(b_1-b_0)/2^k$. With $C$ classes, precision $\eta$ in interval width costs $O(NC(1+\log((b_1-b_0)/\eta)))$ time for $0<\eta<b_1-b_0$. Positive scaling preserves the raw winning class. Recheck post-smoothing decisions, log loss, Brier score and reliability by score bin on independent recordings. An optimum in this one-parameter family gives no guarantee of perfectly calibrated predictions.

### Choosing a threshold or a whole configuration

**Proposed threshold search.** For fixed candidate outputs and scores, accept when $s_i\ge t$. Assign each accepted item loss $a_i$ and each rejected item loss $r_i$. Sort scores from high to low. Begin with all rejected, then add $\sum(a_i-r_i)$ for each tied group. Track coverage and keep the least-cost feasible state. Every threshold produces exactly one such state, so exhaustive evaluation of the states proves empirical optimality in $O(N\log N)$ time and $O(N)$ storage. This shortcut fails if changing a gate changes downstream segmentation, observations or scores. Rerun the affected pipeline in that case.

**Finite comparison.** Fix $M$ feasible configurations and evaluate them on identical independent units. For a deterministic empirical loss, retaining the smallest value after each evaluation gives an exact minimum by induction. In the worst case all $M$ evaluations are necessary when losses are arbitrary and only observable by running a configuration. If an algorithm leaves one untested after observing only 0.5, that loss could be 0 or 1. Those two worlds require different choices for $M>1$. Enumeration is therefore worst-case optimal in the number of such queries. This argument says nothing about the best continuous search or processor speed.

For independent, identically distributed groups and a **fixed** catalog chosen before seeing those groups, let each group's loss lie in $[0,1]$, for example its fraction of clips with any transcript error including failures. [Hoeffding's inequality](https://www.jstor.org/stable/2282952) and a union bound over $M$ configurations give

$$
\Pr\left(\max_j|\widehat R_j-R_j|>\epsilon\right)
\le 2M e^{-2n\epsilon^2}.
$$

Set $\epsilon=\sqrt{\log(2M/\delta)/(2n)}$. With probability at least $1-\delta$, for the empirical winner $\hat j$ and population winner $j^{\ast}$,

$$
R_{\hat j}\le\widehat R_{\hat j}+\epsilon
\le\widehat R_{j^{\ast}}+\epsilon\le R_{j^{\ast}}+2\epsilon.
$$

For $M=10$ and $\delta=0.05$, a conservative uniform margin $\epsilon=0.05$ requires at least 1,199 independent groups. The winner's excess bound is then 0.10. Raw WER is unbounded, so this example cannot certify the historical WER results. Adaptive reuse of the evaluation groups also invalidates this fixed-catalog argument.

**Runtime of a study.** With $J$ outer folds, $K$ inner folds and $M$ configurations, exhaustive nested selection needs $J(KM+1)$ fit-and-evaluate jobs when each outer winner is refitted once. Add final calibration, confirmation and timing repeats. Sum their measured costs since input lengths differ. Paired bootstrap over preaggregated counts for $n$ speakers and $B$ draws costs $O(Bn)$ plus $O(B\log B)$ for sorting the draws. For one practice feature set of dimension $d$ with $n$ eligible examples, direct distances and average-linear selection cost $O(nd)$ per query and $O(n^2d)$ for a complete leave-session-out pass, excluding bookkeeping. Rebuilding every prefix of a growing profile can total $O(n^3d)$. Cache only computations whose inputs, preprocessing, training fold and model are unchanged.

**Why a universal “best so far” claim fails.** Two candidate systems can each win on a different clip. A population concentrated on one clip favors one system, and a population concentrated on the other reverses the ranking. Likewise suppose two equally common hidden states induce the same distribution of observed features. Any binary decision rule then predicts positive at the same rate $q$ in both groups. Its accuracy is $(q+1-q)/2=1/2$. No calibration or recursive testing can recover information absent from those observations. The strongest conclusions here are exact scoring under specified rules, conditional optimization guarantees and the lowest measured WER in a named comparison. The overall procedure has no demonstrated universal superiority.

## 5. Reproduce the checks

Run from the Ubuntu source directory after installing the [build requirements](06-Build-and-Compile-Guide.md). A fresh public clone omits model weights. Review the [model terms](MODELS.md) before setup, especially the visual speech research restriction. Use `./setup.sh --without-lips` and `./verify.sh --without-lips` if omitting those assets. Desktop users can install models in **Model setup**. Score full exports from Windows or macOS with the Ubuntu developer tools.

```bash
./setup.sh
./verify.sh
./bin/lie2me --version
ctest --test-dir build -V
sha256sum models.tsv bin/{evaluate_events,benchmark,compare_decoders} build/test_fmae
OMP_NUM_THREADS=4 OPENBLAS_NUM_THREADS=1 ./build/test_fmae ./models
OMP_NUM_THREADS=4 OPENBLAS_NUM_THREADS=1 LIE2ME_WHISPER_CPU=1 \
  ./bin/compare_decoders --audio --models ./models
```

The optional `./verify.sh --desktop` also tests the Ubuntu desktop in a graphical session. The synthetic diagnostic needs FFmpeg with `flite`. Inspect verbose logs for missing model arguments or skipped fixtures. The [native suites](tests) include simulated landmarks, signal traces, media, capture parsing, reports, practice and model management. An aggregate pass can include tests that never loaded a real model.

For the chapter baseline, the SHA-256 prefixes in command order were `301616285389`, `3be0ae3866fb`, `97de53d400b2`, `cd732aaee7ca` and `fba67f19f3c6`. The FMAE, Silero and Whisper weight checksums matched the manifest. [The audio diagnostic](tools/compare_decoders.cpp) used FFmpeg 8.0.1 and the `slt` synthetic voice. Record the full hashes, build revision, compiler flags, library and driver versions, hardware, thread settings, load, power mode, input hashes, labels, split manifest, random seeds and raw results for new studies. Rebuilds can change executable hashes.

For an independently transcribed English clip and a separate recording without speech or mouthed words, use the [benchmark guide](BENCHMARK.md) for reference and annotation formats. Run from a folder with private output paths and choose fresh filenames.

```bash
./run.sh --analyze clip.mp4 --fast --english --processor cpu --output offline.json
./run.sh --analyze clip.mp4 --english --processor cpu --no-repair --output paced.json
./bin/benchmark offline.json --session-report --reference-file english.txt --expect both --json
./bin/benchmark paced.json --session-report --reference-file english.txt --expect both --json
./bin/benchmark quiet.mp4 --silence --expect both --paced --json
./bin/evaluate_events offline.json annotations.json --tolerance 0.2
```

Repeat with automatic repair enabled by removing `--no-repair`. Inspect `replay` and keep the first pass. For historical crop offsets, speaker selection and the DuckDB commands see the [experiment record](PERFORMANCE.md). Dataset access and the original recordings are separate from the application.

### Investigating a processor test timeout

In [the expression suite](tests/test_fmae.cpp) each of four processor preferences constructs a model, checks invalid input and runs two known tensors. On a host with no compatible GPU, all four can legitimately report the same CPU. A separate asynchronous check warms the model and tests reset and delivery. These operations include reading and allocating the large weights multiple times. A two-minute deadline can expire even if every completed tensor comparison passed. Record the last preference, wall time, backend and any assertion before classifying the failure.

The [Windows build](CMakeLists.txt) budgets 480 seconds for this suite. Its delivery loop advances simulated media time separately from wall time. The score must arrive before the deadline, remain normalized, and disappear after discontinuity or unusable alignment. The tolerances on the two reference tensors remain 0.001 for the CPU and 0.02 for a GPU, strictly per logit in absolute units. An increase to the test budget cannot demonstrate improved frame rate. Time the model separately using [the synchronous benchmark](02-Source-Models.md#81-local-expression-timing-experiment).

A second deadline belongs to [model management tests](tests/test_models.cpp). Reinstalling an expression pack checks its bytes and runs a prediction before the worker confirms readiness. That test allows 150 seconds for the expression reinstall and 30 seconds per other operation. The whole Windows model suite has a 300-second budget. These limits protect the test process from a stalled worker. They do not cancel a player's normal installation after 30 seconds.

### Exhaustive audit of the native scorers

Run the following with Python 3 and assertions enabled. It needs the two Ubuntu tools and no recordings or model weights. The event oracle recursively skips or pairs the first annotation with **any** eligible prediction, including crossing assignments. It uses integer tenths of seconds. There are 35 multisets of zero to three timestamps on four ticks, hence $3\times35^2=3675$ cases at three tolerances. The transcript oracle recursively explores edit operations for 14 nonempty references and 15 possible hypotheses. These deliberately exponential oracles belong on tiny inputs.

```bash
python3 - <<'PY'
from itertools import combinations_with_replacement as multisets, product
from pathlib import Path
import json, math, subprocess, tempfile

def event_best(p, a, d):
    if not a:
        return 0, 0
    best = event_best(p, a[1:], d)
    for j, x in enumerate(p):
        diff = abs(x - a[0])
        if diff <= d:
            m, negcost = event_best(p[:j] + p[j+1:], a[1:], d)
            best = max(best, (m + 1, negcost - diff))
    return best

def edits(x, y):
    if not x or not y:
        return len(x) + len(y)
    return min(1 + edits(x[1:], y), 1 + edits(x, y[1:]),
               (x[0] != y[0]) + edits(x[1:], y[1:]))

with tempfile.TemporaryDirectory() as tmp:
    report, truth = Path(tmp) / "report.json", Path(tmp) / "truth.json"
    times = [t for n in range(4) for t in multisets(range(4), n)]
    cases = list(product(times, repeat=2))
    labels = [str(i) for i in range(len(cases))]
    def rows(side):
        return [{"label": k, "t": t / 10} for k, pair in zip(labels, cases)
                for t in reversed(pair[side])]
    report.write_text(json.dumps(dict(duration=1, frames=25, events=rows(0))))
    truth.write_text(json.dumps(dict(events=rows(1), labels=labels)))
    for d in (0, 1, 2):
        cmd = ["./bin/evaluate_events", report, truth, "--tolerance", str(d / 10)]
        observed = json.loads(subprocess.check_output(cmd))["by_label"]
        for k, (p, a) in zip(labels, cases):
            m, cost = event_best(p, a, d)
            r = observed[k]
            assert r["true_positives"] == m and r["false_positives"] == len(p) - m
            assert r["false_negatives"] == len(a) - m
            err = r["mean_absolute_time_error_s"]
            assert (math.isclose(err, -cost / (10 * m), rel_tol=0, abs_tol=1e-12)
                    if m else err is None)
    seq = [t for n in range(4) for t in product("ab", repeat=n)]
    for x, y in product(seq[1:], seq):
        captions = [dict(source="audio", start=0, text=" ".join(y))] if y else []
        report.write_text(json.dumps(dict(duration=1, processing_seconds=1,
            frames=0, face_frames=0, pose_frames=0, models=dict(audio="ready"),
            kinds=["audio"], captions=captions)))
        cmd = ["./bin/benchmark", report, "--session-report", "--reference",
               " ".join(x), "--expect", "audio", "--json"]
        result = subprocess.run(cmd, capture_output=True)
        assert result.returncode == (0 if y else 1), result.stderr
        r = json.loads(result.stdout)["tracks"]["audio"]
        assert r["edits"] == edits(x, y) and r["wer"] == r["edits"] / len(x)
        assert r["status"] == ("decoded" if y else "abstained")
    print(3 * len(cases), "event cases and", len(seq[1:]) * len(seq), "WER cases passed")
PY
```

The expected line is `3675 event cases and 210 WER cases passed`. The audit also checks a subtle interface rule. The benchmark can exit successfully on a completely wrong transcript if it returned words. Use the error counts, availability and coverage to judge quality.
