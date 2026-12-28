# Practice Lab

Use one local profile for one consenting participant. Practice Lab compares a
measurement window with examples that participant has labeled. For example, a
result of 60% with five neighbors means three of those five examples had the
label. It gives no probability that the current participant feels that way or
is lying. The scripted false label describes the assignment in an exercise.

## Building a useful set

1. Keep the same participant, capture mode, camera angle and recording setup.
   Ask how the participant felt. Available labels are stressed, happy, sad,
   angry, surprised, fearful, disgusted, neutral, calm, tired and focused.
   Leave unknown labels blank. Use the scripted label only when the assigned
   answer is known. The camera's expression scores never fill in these answers.
2. Spread both positive and negative examples across sessions. Each label needs
   at least six of each, at least three different sessions in total and at
   least two sessions representing each answer. More varied independent examples
   give a better test. Editing an identical window in one session updates the
   submitted labels without increasing the count.
3. Start a fresh capture to use new labels. The current capture is excluded
   from its own reference set. Its comparison model stays fixed through the
   session, including after an edit or a clear operation.

## Reading results

Only windows with the exact same measurement names are compared. Each feature
is scaled by its observed standard deviation, or by 0.02 when that is
smaller (0.15 for the variability of the active flag). A single short
pause therefore does not put a window out of range.
Lie2Me uses the five closest examples by root-mean-square standardized
distance and includes every tie at the boundary. The displayed count may
therefore exceed five.

| Status | Meaning |
| --- | --- |
| Insufficient | Too few usable examples, sessions or held-out labels. |
| Incompatible | Examples exist for this label under a different feature set. |
| Out of range | The fifth neighbor is farther away than the profile's support limit. |
| Ready | A percentage can be reported for this neighborhood. |
| Learning this session | Scripted false only. The session has no norm to compare with yet. |
| Combined cues | Scripted false only. One score for all cues replaces the count of neighbors. |
| Need a steady face | The face was lost for too long in the last eight seconds. |

The support limit is the 95th percentile of fifth-neighbor distances obtained
while excluding each example's own session, using the full reference scale.
The validation score uses a separate calculation. Each session is held out in
turn, and the remaining sessions provide both the scaling and the votes.
Validation requires at least five training examples per scored fold. A strict
majority predicts yes. Ties count as negative predictions and are also logged
separately. The confusion counts include held-out examples before the live
range check. Balanced accuracy averages the proportion of positive examples
classified correctly and the proportion of negatives classified correctly.
A constant answer scores 50% when both classes are present. A high score may
reflect the room, prompt or recording conditions. It does not establish a
general ability to infer emotion or truthfulness.

Every label except Scripted false uses this method. Feeling tired or calm can
last for a whole session, so those labels compare the plain measurements.
Scripted false is out of range when a window lies farther from the average
example than 95% of the held-out ones.

## Lie Meter Experimental

Select **Enable comparison** before a session. Use **Label last 8 seconds**
after a known prompt. Mark **Scripted false** as **Yes** after a deliberately
false answer and **No** after a known true answer. Vary the prompts and mix
the order. A comparison in the next session uses only earlier sessions.

**Scripted lie match** treats an answer as an event inside a session. It
looks at how far each cue in the last eight seconds moved from the mean of
earlier windows in the same session. Camera angle, microphone gain and mood
differ between sessions and cancel out. This needs about 23 seconds of input
before the first match. The cues are pitch, loudness and share of speech, lip
press, the angles of the head, blink rate and the facial and body movements.
A cue that could not be measured counts as unchanged, so a short look away
does not discard the window.

One linear score combines the cues. It is a ridge regression on the saved
answers in which both answers carry the same total weight. The penalty grows
with the number of cues. No cue counts beyond three standard deviations.

Each session is held out in turn and scored by the others. A logistic curve
through those held-out scores turns a new score into a percentage. 50% means
that the cues favor neither answer. 80% means that about four in five similar
practice windows were scripted false, if both answers are equally common. A
profile without a usable difference stays close to 50%.

The dial requires at least six held-out examples of each answer, more correct
than incorrect predictions for each answer and held-out scores that separate
the answers by two standard errors in a Mann–Whitney test. In simulated
profiles without any difference, 3–9% passed. Windows from one session
resemble each other, so this check is a screen and not a proof. It measures
the exercise and gives no real-world deception rate. An unfamiliar window, a
disabled comparison or inadequate examples leave the baseline view in place
when tracking is adequate.

Use the link on the meter to open Practice lab. **Add practice labels** means
the current combination of inputs needs more examples. **Check practice inputs**
means this profile has labels from a different recording setup. **Check practice
range** means the current measurements are too far from the saved examples.
**Review practice results** opens the checks on earlier sessions. Choose
**New session** before enabling comparison again after a session ends.

**Baseline change** starts after the first ten usable seconds of each
signal. For pitch these are seconds of speech, including consonants and pauses
of up to a second. A face lost for up to three seconds withholds the reading
and keeps the baseline, and so does a second body without a second face. A
second face or a sudden jump starts over.

The reference then grows to a minute and trails the present by up to ten
seconds. It is always reduced to 50 evenly spaced samples. The score combines
the size of smoothed departures in either direction relative to each signal's
reference mean and scale. A departure counts only as far as it has lasted for a
second on the same side, or for two seconds of speech in the case of pitch. The
weights of the cues follow their average effect in published experiments, with
pitch first, then lip press, chin raise and facial expression. The first three
tend to rise in false statements and the face tends to look less pleasant, so
the opposite counts a quarter as much. **Voice**, **Face** and **Body** show the
same comparison for each group of cues alone.

The meter compares only signals that are calibrated and currently usable. Small
differences within a margin count as ties and do not raise this rank. The margin
grows with the number and weight of the cues, so a head turn alone does not
move the dial.
Still, clear input can read zero. Missing or stale input displays a dash. Reset
the baseline when the participant changes.

The baseline percentile is not stored in the final report. If comparison is
enabled, neighborhood votes and the scripted match can appear in its practice
history.

## Storage and tests

The version 1 JSON profile holds feature values, their change from the
session norm, chosen labels and SHA-256 session digests. Examples saved without
that change use the mean of the examples saved in the same session. Sound-only
examples from v0.1.2 lack the current cues. Record new ones for the scripted
match. The profile itself stores no audio, images or captions. The app replaces
the file atomically with owner-only read and write permissions. Treat the measurements and labels as sensitive. They are stored
unencrypted. Clearing removes the profile file. A running session can still
retain its existing in-memory comparison until it finishes.

The standalone tests in tests/test_reference.cpp generate feature vectors.
They check session exclusion, missing labels, support limits, tied votes,
validation counts, match eligibility, shifts between sessions, profiles without
any difference, frozen snapshots, relabeling, failed writes and deletion.
They test the implementation only. They provide no human validation.
