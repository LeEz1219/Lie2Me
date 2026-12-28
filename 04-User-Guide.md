# 04 · Lie2Me user guide

**Lie2Me v0.1.2 | Ubuntu, Windows x64 and Apple M-series Macs**

Choose a first round. [Follow the sample recording](#try-the-missing-keys) without recording yourself, [play live](#1-play-a-one-minute-round) with a camera or microphone, or [play a scripted game](#6-play-the-scripted-comparison-game) with a willing partner.

**Read the label above the dial before reading the number.** The dial can rank a change from your starting position or a resemblance to examples you marked earlier. Neither reading gives the chance that someone is lying. Use the game with a willing participant who knows what you will measure and save. Avoid using it to judge someone's credibility, character or state of mind.

[First round](#1-play-a-one-minute-round) · [Setup](#2-open-the-app-and-prepare-the-models) · [Processor](#3-choose-a-processor) · [Inputs](#4-choose-what-to-analyze) · [Live readings](#5-read-the-session-cards) · [Practice game](#6-play-the-scripted-comparison-game) · [Summary](#7-finish-and-review-the-session) · [Exports](#8-save-and-protect-your-results) · [Troubleshooting](#9-troubleshoot-a-session)

## Try The missing keys

Start with this 42-second story if you prefer to leave the camera and microphone off. The screenshots show the actual Ubuntu v0.1.2 desktop in dark and light mode. The audio comes from a synthetic voice reading an original script, generated with FFmpeg’s Flite filter and the SLT voice. The pitch and pace change for four lines in the middle.

1. [Save The missing keys.wav](https://raw.githubusercontent.com/LeEz1219/Lie2Me/main/docs/demo/The%20missing%20keys.wav) to your computer. If the browser plays it, use its download menu. You can also find the file in `docs/demo/` in the repository.
2. Open **Model setup**. Install **Audio to English** if needed and check that its switch is on. Leave personal comparison off for this round.
3. Return to **Session** and click **Open file**. Select the WAV. Leave **Audio** and **Audio is English** checked. Verify that **Lie Meter** is on, then click **Start session**. The app analyzes file audio silently. To hear the original, play the WAV in your usual audio player.

![Standby screen with The missing keys.wav selected, Audio is English checked and Start session at the upper right.](docs/screenshots/open-file.png)

*Before playback, the clock reads zero. Video is unavailable because the WAV contains only sound. The illustration in standby will give way to the measured audio waveform.*

### Watch the same sentence change

| When | Where to look | What to notice |
| --- | --- | --- |
| Start | **English captions** | The first sentence is “I put my keys on the kitchen table.” The meter needs usable speech to establish a baseline. |
| Around 16 seconds | **Audio** and **Lie Meter** | The same sentence returns in a higher voice. Watch the pitch in Hz and the cue beside the dial. |
| Around 23 seconds | **Baseline change** | In this run the only calibrated cue was voice pitch. The current change ranked above the 50 baseline samples. |
| Around 26 seconds | **English captions** | The voice returns to the original range. The same words appear again. The pitch estimate and dial may take time to settle. |

![Live audio at 23 seconds. The meter shows 100th percentile for voice pitch, with one calibrated cue and 50 baseline samples.](docs/screenshots/live-captions.png)

**What does 100th percentile mean here?** The voice was deliberately changed. The script makes no claim about the speaker’s honesty. A high reading can result from delivery alone. If yours differs, first check whether the meter has finished calibrating and whether it lists the same cue. The [session summary](#7-finish-and-review-the-session) shows one reason to check the captions against the [original script](docs/demo/transcript.txt).

## 1. Play a one-minute round

If this is a fresh installation, [prepare the models](#2-open-the-app-and-prepare-the-models) first. This round needs **Face & body tracking** for video. You can skip captions and Practice lab.

1. Open **Session**. Select **Camera & mic** and choose your devices below the preview. For a silent round choose **Camera**. For voice alone choose **Mic**.
2. Set the camera on a stable surface near eye level. Light your face from the front. Keep one person in view with eyes and mouth unobstructed. Keep the shoulders and wrists visible if you plan to try gestures.
3. Leave **GPU · Auto** selected and **Lie Meter** switched **On**. If you will speak English and want audio captions, enable **Audio is English**. Click **Start session**.
4. When **Live** appears, spend at least ten usable seconds sitting normally. For a microphone round, speak naturally throughout calibration. Say a familiar sentence such as “I put my keys on the table this morning.” Wait for **Baseline change** to show a percentile.
5. Repeat the sentence. Then change one thing at a time. Turn your head slightly, raise a hand, or repeat the sentence with a higher pitch. Return to your starting position between changes. Watch **Most changed** and the **Movement** bars. The dial responds most to a higher pitch and pressed lips. A turned head or raised hand moves its own bar more than the dial.
6. Click **Add note** in the **Event log**, type “Raised left hand” and submit it. Say the original sentence again while sitting still. Compare the dial with your earlier reading.
7. Click **End session** and wait for **Session summary**. Check how much time your face, mouth and wrists were visible. To keep the results, click **Export report** before choosing **New session**.

![Camera and microphone standby screen with a face illustration, input selectors and Start session.](docs/screenshots/camera-standby.png)

*The green face is the standby illustration. Choose the camera and microphone below it. The live picture begins when you start the session.*

Try making the dial move while saying something true. Then keep a steady delivery while saying something obviously imaginary. The useful question is which visible movement or voice change accompanied the reading. The answer may be as simple as a livelier tone of voice.

## 2. Open the app and prepare the models

### Launch

The public source checkout omits model weights. Follow the [platform build instructions](06-Build-and-Compile-Guide.md) if you have source files only. Once the desktop is installed, you can use its controls without a terminal.

| Platform | How to open |
| --- | --- |
| Ubuntu | Open the installed Lie2Me launcher. From a fresh development checkout with dependencies installed, run `./setup.sh --without-lips` to fetch the core models and build, then `./run.sh`. Use `./setup.sh` for the complete set only if your use qualifies for the research-only visual speech model. |
| Windows x64 | Open `Lie2Me.exe`. For a local native build it is under `build\windows\stage\bin\`. Keep the whole `stage` directory together. |
| macOS on an Apple M-series Mac | Open `Lie2Me.app`. For a local native build it is under `build/macos/stage/`. Use the Apple silicon build. |

Allow camera or microphone access when you plan to use those inputs. You can begin with a local recording instead. The top bar has three tabs. **Session** runs the analysis, **Practice lab** stores optional labeled examples, and **Model setup** manages the local models.

### Install only what you need

1. Go to **Model setup** before starting a session. Each row shows a version, size, status, action button and **On/Off** switch.
2. Click **Install** for a missing component. Start with the first row for video or **Audio to English** for speech. Let each task finish before selecting another. First-time downloads need a network connection.
3. Check that each component you intend to use is **Installed** and switched **On**. A switch controls future use. Switching a model off keeps its files on disk.
4. Return to **Session**. Once the needed models are available, analysis runs on the device. You can use them offline.

| Model | What it adds | When to choose it |
| --- | --- | --- |
| **Face & body tracking** | Face, eye and mouth measurements, body movement, tracked events, facial tension and lightweight expression matching | Enable for the full video dashboard and for practice with video. |
| **FMAE ViT-Large** | The larger seven-category expression model | Enable tracking first. For quicker updates, switch FMAE off and keep tracking on to use MobileFaceNet. |
| **Audio to English** | Speech detection and English transcription or translation from sound | Enable for spoken audio captions. Audio levels and pitch can still be measured with transcription off. |
| **English lip reading** | A separate English caption track using the image alone | Use only for non-commercial research under the [model terms](MODELS.md). It can use its own face detector when tracking is off. This detector does not fill the movement or expression cards. |

![Model setup showing installed tracking, FMAE, audio and visual speech groups with switches and Reinstall buttons.](docs/screenshots/model-setup.png)

*This installation has all four groups. On a new installation, look for **Install** where this example shows **Reinstall**. Only the audio group is needed for the sample story.*

A fresh FMAE download can transfer about 3.64 GB. Allow about 5 GB of free space while the app prepares the 1.21 GB inference file. You can begin with tracking and MobileFaceNet.

**Maintenance.** **Check for updates** contacts model publishers. **Update** applies an available compatible version. **Repair** restores a damaged or incomplete installation. **Reinstall** prepares the current version again. Use **View progress** from Session or **Cancel** in Model setup if needed. Wait for verification and activation before starting a session. Model changes and processor selection are locked while a session or model task is active.

## 3. Choose a processor

Leave **Automatic** selected for your first run. Later, compare settings on the same short file to see which gives usable update speed on your computer.

1. Click the chip button beside the appearance icon in the top bar. Initially it reads **GPU · Auto**. Later it shows your saved choice.
2. In **Graphics processor**, read the device names under each option. A dimmed class is unavailable. Choose a class or **CPU only**.
3. Click **Save**. The setting applies to the next session and stays with this profile. **Cancel** keeps the previous setting.

![Graphics processor dialog with Discrete GPU selected, Intel Iris Xe and NVIDIA RTX 3050 listed, and Save at the bottom right.](docs/screenshots/graphics-processor.png)

*Here Discrete GPU is selected in the dialog. The button behind it still says GPU · Auto until Save is clicked. Your device names will depend on your computer.*

| Choice | FMAE expression analysis | Audio transcription |
| --- | --- | --- |
| **Automatic** | Tries discrete graphics, integrated graphics, then CPU | Uses a compatible NVIDIA GPU on Ubuntu or Windows, or the Apple GPU on an M-series Mac, with CPU fallback |
| **Integrated GPU** | Uses integrated graphics, including Apple silicon | CPU on Ubuntu and Windows, Apple GPU when supported on macOS |
| **Discrete GPU** | Uses a separate compatible graphics card | Compatible NVIDIA GPU or CPU |
| **CPU only** | CPU | CPU |

The list reflects the graphics devices detected for expression analysis. If several devices share a class, each model uses its first compatible device in that class. A specific GPU choice can fall back to CPU. For example, an integrated GPU can run FMAE while the audio model runs on the CPU. Tracking, visual speech and MobileFaceNet use the CPU. The operating system handles screen rendering.

During a session, check **Expression & practice** for the model and processor actually in use. Hover over the FMAE model name for the device name. Hover over the **Audio** tag in **English captions** for the transcription backend. **MobileFaceNet · fallback** means that the smaller model has taken over. Compare results from the same active model when judging changes.

## 4. Choose what to analyze

### Live input

Choose an input at the top of **Session**, then select devices from the menus below the preview. Use **Refresh devices** after plugging in a camera or microphone. Start only when the selected names match the devices you intend to use.

| Input | What to expect |
| --- | --- |
| **Camera & mic** | Live video and sound. The audio track can hear someone outside the image. Keep one visible speaker and a quiet room. |
| **Camera** | Video without a microphone. Visible movements and English lip reading can work without sound. |
| **Mic** | Audio without a camera. The animated portrait responds to the audio display. There is no tracked face. Speak clearly to supply pitch samples for the meter. |

A steady 25–30 frames per second is a useful goal for video. For lip reading, prioritize a clear view of the mouth. For posture and hand movements, move back enough to show the shoulders and wrists. A wide scene can make the mouth too small to read.

### Existing recording

1. Click **Open file** and choose a local audio or video file. You can also choose **File** and click **Start session** to open the picker if no file is selected.
2. Read the filename and inspect **Video** and **Audio** below the preview. Available tracks start checked. Leave at least one selected. Clear **Audio** to study only the pictures or **Video** to study only the sound. The app analyzes a recording's sound silently.
3. Leave **Recover skipped work** checked for a more complete final report. Turn it off to study the first pass alone.
4. Choose the audio language setting if available, then click **Start session**. The file runs at its original speed and finishes automatically. **End session** stops early, so only the analyzed portion is available.

**Audio is English** requests direct English transcription. Leave it unchecked for automatic language detection and translation into English. It applies to the sound track alone. The lip reader expects spoken English even when audio translation is on.

### Make the dashboard your own

- Click the appearance icon beside the processor button to cycle through **automatic**, **light** and **dark**.
- Choose **Arrange cards** before, during or after a run. Drag the handles, or use the arrow buttons and **Left**, **Right** or **Full width** menus. Try putting English captions across the full width. After a session, the four summary tiles can be reordered within their row.
- Choose **Save layout** to remember the changes for this profile. **Cancel** restores the prior layout. To start over, choose **Reset to default** and then **Save layout**.
- Click **How to read results** at the bottom of Session for a quick explanation and the report location. Click **Done** to close it.

## 5. Read the Session cards

### Preview and tracking

The status changes from **Standby** through **Loading** to **Live**. The timer shows session time. For a file, the progress bar follows the recording. Watch the message at the bottom of the preview. **Face tracked** indicates that the visible face passed the current checks. **Move closer to the camera**, **Look toward the camera** and **Check eye visibility** are prompts to adjust the scene. Lip reading stops when the head turns more than 30° from the camera. Expression and movement readings continue up to 40°.

Click **Overlay** to hide or show the tracking lines. Yellow traces the mouth and blue marks other tracked shapes. This changes the display only. If a second person enters, tracking may pause or become confused. The app does not verify identity.

The number marked **input** describes incoming frames per second. **Tracked FPS** describes how quickly the app is analyzing them. If tracking falls behind, reduce competing work, improve lighting, try a lower camera resolution if your camera software supports it, or turn off an unused model.

### Lie Meter Experimental

The dial appears during the round. The switch controls this card independently of the caption tracks.

| Display | How to read it |
| --- | --- |
| **Calibrating** | The app is collecting ten usable seconds. Pauses in tracking or silence can lengthen the wait. |
| **Baseline change** | The app compares the size of current changes with 50 samples of your earlier behavior, starting with calibration and extending to the last minute. Changes in either direction count once they have lasted a second, or two seconds of speech for pitch, but a drop in pitch, lip press or chin height, or a more pleasant face, counts a quarter as much as the opposite. A lasting change slowly becomes part of the reference. At the 80th percentile the change exceeded 40 of those samples after a small allowance for jitter. |
| **Voice**, **Face** and **Body** | The same comparison for each group of signals alone. The dial combines them, so several moderate changes together can move it further than one. A dash means that the group has no usable signal. |
| **Using** and **Most changed** | The first line identifies available signals. The second highlights up to three changes contributing most strongly. The mix can include voice pitch, lip press, lowered brows, blink rate, facial expression, chin raise, head turn and hand or torso motion. |
| **Near your usual range** | The contributing signals are close to the starting reference. A measured zero is possible. |
| **Scripted lie match** | The main dial now shows how closely the last eight seconds match your scripted false examples. 50% favors neither answer. Read the held-out result and the smaller **Baseline change** line separately. See the [game instructions](#6-play-the-scripted-comparison-game). |
| **—** | The app lacks a fresh, usable reading. Wait for the status to clear before interpreting the dial. |

A face lost for up to three seconds pauses the reading and keeps the calibration. A second face, a sudden jump or a longer absence starts it over. The downloadable v0.1.2 ZIP has an earlier meter that shows a percentile in both modes and starts over whenever the face is lost.

Choose **Recalibrate** during a running session to establish a fresh baseline after changing position or equipment. Turning the meter off clears the baseline. Turning it back on starts again. Start a separate session and use a separate practice profile when switching people. Recalibration alone leaves saved examples intact.

### English captions

The two lines are independent estimates. Each timestamp marks the start of a segment.

- **Lips** uses visible mouth movements. A first draft may be requested after about 1.8 seconds of usable video. Processing takes additional time. Words like “pat,” “bat” and “mat” can look alike.
- **Audio** uses the microphone or file soundtrack. Longer utterances can produce a first draft after roughly 3.2 seconds. A pause can cause an earlier final caption. A voice out of frame can appear here.
- **Draft** means the words may change or disappear as more context arrives. **Limited tracking** flags a visual result affected by poor tracking. Treat it cautiously.
- **Track off** means that track is inactive. **No captions decoded** means no words survived processing. Neither establishes that nobody spoke.

For disagreement, check noise, the visible speaker, dubbing, mouth visibility and language. Recheck names, numbers and negatives against the original recording whenever possible. A discrepancy between tracks gives no evidence of dishonesty.

### Expression & practice

The seven categories are **Joy**, **Sadness**, **Anger**, **Surprise**, **Fear**, **Disgust** and **Neutral**. Their scores add up to roughly 100% after rounding. Think of them as the model distributing its match across seven choices. An 80% Joy match can occur while the person is posing or speaking. Even an unfamiliar face shape has to be divided among those choices.

**Facial tension** has its own scale. It rises when brow lowering and lip pressing occur together. Reading small print, concentrating and speaking can all change the bar. It cannot establish stress. To compare movements with a person's own stress labels, click **Compare stress and other labels** before a session. **Practice match** uses saved examples and is explained below.

### Movement, sound and the Event log

Movement bars have separate scales. Compare the same bar over time under similar conditions. A 60% hand movement and 60% eye closure represent different quantities. A dash means a measurement is unavailable.

| Readout | What to watch |
| --- | --- |
| **Smile**, **Brow raise**, **Eye closure**, **Lip motion** | Raised mouth corners, raised brows, closing eyelids and changing mouth shape. Chewing and yawning can move the lip bar. |
| **Head turn**, **Shoulder tilt** | Turning away and the slope of the shoulder line. A tilted camera changes apparent posture. |
| **Hand motion**, **Torso motion** | Wrist movement relative to shoulders and changes in body position or size in the image. Keep the wrists visible and the camera still. |
| **Sampling**, **Camera motion**, **Pan corrected** | Body tracking may skip a frame under load. The app can compensate for some camera movement. A fixed view is more reliable. |
| **Audio** bars and **dBFS** | Recent sound levels. A value closer to 0 dBFS is louder. Repeated clipping can distort speech. Reduce microphone gain if needed. |
| **Hz** | Estimated pitch when there is a clear periodic sound. A blank reading during a pause is normal. Musical tones and harmonics can also produce readings. |

The **Event log** lists recent detected movements and your notes, newest first. A brief blink-like closure and **Eyes held closed** use different timing rules. A quick raised hand can move a bar without lasting long enough to log **Wrist above shoulder**. Events can also be missed because of blur, obstruction or slow video.

Choose **Add note**, enter a short description of up to 300 characters and click **Add note** again. The time is recorded when you submit. A note added after the session has the ending time. Add notes before exporting, or export again to include later changes.

## 6. Play the scripted comparison game

You need one willing participant, a consistent recording setup and a set of harmless prompts with known answers. This is optional. Skip this section if you only want captions, movement or the baseline dial.

![Practice lab before any examples have been saved, with the enable checkbox and reference coverage table.](docs/screenshots/practice-lab.png)

*An empty profile starts with zero labeled windows. A dash under BA means there is no balanced accuracy estimate yet. The button for labeling a window becomes available during an eligible session.*

### Prepare a round

1. Pick a simple game. For example, privately show the participant a colored card. Ask them to describe it in a full sentence. On some turns they describe the actual card, and on others they deliberately describe a different card. Keep the card outside the camera view. Use varied prompts and mix the order.
2. Agree on what counts as a true or deliberately false turn before playing. Avoid linking one answer to a particular room, voice, gesture, phrase or camera position. Otherwise the app may learn that incidental difference.
3. Before starting, open **Practice lab** or click **Set up scripted comparison** on the meter. Check **Enable comparison for the next session**. This setting starts off. If the previous summary is still open, save it if needed and click **New session** first.
4. Return to **Session**. Use the same camera, microphone and input combination each time. For video, enable **Face & body tracking**. Leave the Lie Meter on if you want the dial. Click **Start session**.

### Save one example

1. Start with about half a minute of ordinary conversation. The scripted comparison judges each answer against the rest of its session. Then allow the participant to complete a turn with at least eight steady seconds of usable input. Avoid including two different answers in the same window.
2. Open **Practice lab** while the session runs and click **Label last 8 seconds**. Check **Window ending at** to confirm the time. This captures the preceding window for labeling. The session continues.
3. For **Scripted false**, select **Yes** for a deliberately false answer and **No** for a known true answer. Leave it on **Skip** if the answer is unknown.
4. For **Stressed**, **Happy**, **Sad**, **Angry**, **Surprised**, **Fearful**, **Disgusted**, **Neutral**, **Calm**, **Tired** and **Focused**, use the participant's own answers. **No** records an explicit negative. **Skip** leaves that label unanswered. A person can report several feelings in one window.
5. Select at least one label, then click **Save example**. Check **Reference coverage**. Wait for at least eight new seconds of steady observations before saving another window. **Cancel** dismisses the dialog without saving.

The app stores a summary of the measurements for that window. It does not use the expression model's seven category scores or the facial tension bar as practice features. A saved window helps later sessions. The current session continues to use the reference set it had at the start.

### Build enough examples

A simple schedule is two true and two deliberately false examples per session for three separate sessions. Mix their order each time. End each session, review it, export if desired and choose **New session**. Re-enable comparison before starting the next one.

| After | Scripted false, Yes | Scripted false, No | What to do |
| --- | ---: | ---: | --- |
| Session 1 | 2 | 2 | Keep the setup and vary the prompts. |
| Session 2 | 4 | 4 | Check the recorded counts for this participant. |
| Session 3 | 6 | 6 | Check held-out results and any warnings. |
| Session 4 | Use prior examples | Use prior examples | Play fresh turns and compare the readings with the assigned answers. |

These are minimum counts for the example schedule. **Each label** needs at least six Yes and six No examples across at least three sessions, with each answer present in at least two sessions. Only comparable measurements count together. The same requirements apply separately to stress or another self-reported label. More varied sessions can make the comparison more informative.

The scripted dial usually needs more than the minimum. In simulations with clear differences, it appeared for about six in ten participants after 40 answers across five sessions and for nearly all after 80 across ten. If a person's answers show no usable difference, it usually stays hidden however many you save.

### Understand the three numbers

**1. Yes / nearby and Share.** For every label except Scripted false, the app finds the five most similar earlier examples for a label and includes any ties at the boundary. Three Yes labels out of five give a 60% share. For Stressed this means three earlier windows were labeled stressed. It says nothing about the intensity of stress now.

**2. Held-out BA.** Balanced accuracy checks earlier sessions one at a time against the others. It averages how often each answer was classified correctly. For example, 5 of 6 Yes and 3 of 6 No correct give about 67% BA. A constant answer scores 50% when both answers are present. Tied votes count as No. Review both error counts in **Reference coverage**. In this example the No answers were correct only half the time, so the scripted dial would be unavailable.

**3. Scripted lie match.** The dial combines how far pitch, lip press, blinks, head angles and the other cues moved from the rest of this session. The percentage is calibrated on held-out sessions. At 80%, about four in five similar practice windows were scripted false, if both answers are equally common. The app requires at least six held-out examples of each answer, more correct than incorrect predictions for each answer and a difference that luck would rarely produce. Expect to need more than the minimum. Even a qualifying result can reflect the prompts, room or delivery.

| If the app says | What to try |
| --- | --- |
| **Need more labels** or **Add practice labels** | Review the Yes and No counts for this label across sessions. |
| **Different inputs** or **Check practice inputs** | Restore the previous combination of camera, microphone and body framing. |
| **Outside range**, **Unfamiliar** or **Check practice range** | This window is too far from familiar examples. Check the setup or collect representative examples. |
| **Learning this session** | The match needs about 23 seconds of the current session first. |
| **Review practice results** | Inspect the held-out mistakes. The app may have enough examples for nearby votes while the stricter dial checks remain unmet. |

If the scripted comparison is unavailable, the meter can continue to show baseline change. See [Practice lab calculations](REFERENCE.md) for the full rules.

## 7. Finish and review the session

1. Click **End session** or let a complete file finish. Wait through **Finishing** while remaining work is processed. Captions can still change.
2. If **Recovering** appears, the app is reprocessing the original file after missed work, limited tracking or expression scores that arrived too late for playback. It repeats only the track that needs it, shows an estimate of the time left and, on a CPU, scores expressions up to about once per second. Leave the file in place. **Cancel recovery** keeps the first pass. A successful recovery can replace final measurements, events and captions. The live caption history, delays and practice history still describe the first pass. Live camera and microphone losses cannot be replayed.
3. Read any warning or failure message before interpreting **Session summary**. Use **Earlier** and **Later** to browse a finished caption track longer than 60 entries.
4. Review the following measures in order. Look at coverage before comparing averages.

| Summary item | How to read it |
| --- | --- |
| **Duration** and **Frames analyzed** | Time covered and video frames processed. Compare with the recording length and check for skipped work. |
| **Usable lip frames** | Share of processed frames passing the tracker's mouth checks. It can be blank when face tracking was off, even if independent lip reading produced captions. |
| **Sound activity** | Share of processed audio time at or above the level threshold of −52 dBFS. Room noise can qualify. |
| **Session measurements** | **Mean** weights valid observations by time. **Peak** is the highest observed value. **Samples** counts readings and may include reused expression scores. A high peak with a low mean may reflect a short event. |
| **Time observed** | Seconds and share of the session with usable face, eyes, mouth, wrist, torso or rapid movement data, plus camera motion and pan correction. Availability differs by region. |
| **Gaps and rejected input** | Reasons and occurrence counts for skipped measurements. Check these when one bar seems unusually quiet. |
| **Decoder delay** and **Live display delay** | How long captions took to become available and to appear on screen. A median of 1 second means half the observed delays were at or below 1 second. The 95th percentile describes slower cases. Missing captions supply no delay sample. |
| **Final practice match** | Counts for the last eight seconds of the first pass, when those measurements are usable. The live dial disappears from the summary. |

For example, 90% face coverage and 30% mouth coverage can occur when a hand obscures the mouth. Face movement may still be useful, while a missing lip caption tells you little about what was said.

### Read the sample summary

![The session summary in light mode shows 73 percent sound activity, no video frame measurements and the final captions.](docs/screenshots/session-summary.png)

In the sample run, **73% sound activity** describes time above the audio threshold. The blank frame fields are expected for a WAV file. At about 29 seconds the caption reads “code pocket.” The [script](docs/demo/transcript.txt) says “coat pocket.” One similar-sounding word changed the meaning. Listen to the source before quoting it. Your transcription may differ.

## 8. Save and protect your results

Click **Export report** on the completed session, wait for **Saved to**, then click **Show folder**. Save before **New session** or closing the app. Each export creates a dated folder.

| File | Use |
| --- | --- |
| `report.html` | Open locally in a browser for a readable, printable report. |
| `report.json` | Review detailed captions, events, notes, diagnostics, timing, model states and optional practice comparison history. |
| `timeline.csv` | Open in a spreadsheet for one-second measurement summaries. Preserve missing cells as missing. |
| `audio.srt` and `lips.srt` | Load separately as subtitles against the original recording. Each nonempty final track gets its own file. |

Raw camera and microphone streams are not saved by the desktop. Exports contain no source media or meter percentiles. A transcript, note, movement summary or practice match can still reveal sensitive information. Check each file before sharing it.

The default profile is `~/Lie2Me/` on Ubuntu and macOS, or `%USERPROFILE%\Lie2Me\` on Windows. It contains `reports/`, preferences in `settings.json`, model selections in `models.json`, downloaded model packs when needed and optional examples in `practice.json`. These local files are unencrypted. Lie2Me opens one window per profile, because a second one could overwrite practice examples. If `practice.json` cannot be read, the app keeps it under a new name beginning with `practice-damaged` and starts an empty profile. For different participants, use separate operating system accounts or set `LIE2ME_HOME` to a different private directory before launching each instance.

To clear practice data, finish the session, open **Practice lab**, click **Delete local examples** and confirm **Delete**. This removes the current profile's saved examples. Existing reports remain where you exported them. Delete unwanted report folders separately.

## 9. Troubleshoot a session

| Symptom | First checks |
| --- | --- |
| Start or processor controls are dimmed | Let the model task finish or cancel it. Wait for any active session to finish. Choose **New session** to return to input setup. |
| No camera, microphone or picture | Check the privacy shutter, OS access permissions, selected device and competing apps. Reconnect and click **Refresh devices**. The app will not silently change cameras after a failure. Try the other input alone or a file. |
| An expected GPU is dimmed | Check the connection and drivers. Restart the app after changing hardware or drivers. Choose Automatic or CPU only to continue. |
| The meter stays blank | Check that the switch is on and the status reads Live. For video, enable tracking, keep one face visible and steady the camera. For audio alone, speak continuously at a clear level. Allow ten usable seconds. |
| Few or no captions | Check the selected file tracks and model switches. For Lips, move closer and keep the mouth visible. For Audio, check the level and language setting. Allow a pause for the final sentence. |
| Practice cannot save a window | Enable comparison before starting. Wait for eight fresh seconds with stable measurements on all selected inputs. After a save, collect another full interval. |
| Visible lag or missing movement | Review tracked FPS and skipped work. Switch off FMAE for MobileFaceNet, disable unused tracks, close other heavy workloads or use file recovery. |
| A model is missing or damaged | Open **Model setup** and choose **Install** or **Repair**. Check connectivity and free disk space, then retry. |

### Optional command-line checks

The following examples use the Ubuntu source launcher. For the native builds, invoke the installed Lie2Me executable with the same flags. The desktop reads saved model choices and the processor preference. For command-line analysis specify the model directory and processor yourself if the defaults differ. Lie Meter and interactive practice are desktop features.

```bash
./run.sh --help
./run.sh --check
./run.sh --open "sample.mp4"
./run.sh --analyze "sample.mp4" --fast --english --processor cpu --output result.json
./run.sh --analyze "sample.mp4" --video-only --no-repair --export ./reports
```

- `--check` lists device, graphics and model inventory. `--check-camera` **activates the camera** briefly to count frames without saving video or opening the microphone. To select a camera, add `--camera` followed by its exact ID from `--check`.
- `--open` opens a file in the desktop. `--analyze` runs a file from the terminal. `--fast` skips playback pacing and drafts. `--live` starts device capture until Ctrl+C. `--video-only` and `--audio-only` limit the input channels.
- `--processor` accepts `auto`, `integrated`, `discrete` or `cpu` with `--analyze` or `--live`. `--models` selects a local model directory. `--no-fmae`, `--no-lips`, `--no-asr` and `--no-pose-face` disable specific models. `--meters-only` disables all analysis models.
- `--output` writes JSON. `--export` saves a report bundle. Use fresh paths in a private location. Without `--output` the terminal can display sensitive report contents.

For more detail see [audio](AUDIO.md), [visible speech](VISUAL-SPEECH.md), [movement and expressions](VISION.md), [benchmark commands](BENCHMARK.md) and [accuracy and testing](05-Accuracy-and-Testing.md).
