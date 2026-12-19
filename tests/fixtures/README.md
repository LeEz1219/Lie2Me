# Synthetic speech fixture

The Qt audio test decodes `quick-brown-fox.flac` so it can check speech recognition
even when FFmpeg lacks the optional `flite` filter. It contains the same 57,040
mono samples as the Linux test, including 0.6 seconds of added silence.

To regenerate it from the repository root, use FFmpeg 7.1.5 and Flite 2.2 with the
CMU US SLT voice.

```sh
ffmpeg -nostdin -v error -f lavfi \
  -i "flite=text='The quick brown fox jumps over the lazy dog':voice=slt" \
  -af apad=pad_dur=0.6 -ac 1 -ar 16000 -c:a flac -compression_level 12 \
  -metadata_header_padding 0 -bitexact tests/fixtures/quick-brown-fox.flac
```

The SHA-256 of the decoded 16-bit little-endian PCM is
`a45ae32cb995559e885333b5560bed7adb73d91846b1d98b640d3cc47de57dab`.
