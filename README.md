# Distributed Video Transcoding Engine

A video transcoding engine in C++20 that turns one video into several qualities,
such as 1080p, 720p, 480p and 360p, as streaming services do. It splits the video
into segments, transcodes them with FFmpeg, and merges them back together. I'm building it to learn
about distributed systems, concurrency, networking and operating systems.

**Status:** Phase 1 of 4 is complete, and Phase 2 is in progress. The engine currently
runs on one machine and transcodes one segment at a time. The coordinator's task list
and network service and the worker program are built; the coordinator program that
connects them comes next.

## How it works

```text
input ─→ split ─→ segment 0 ─→ transcode ─┐
  │            ├→ segment 1 ─→ transcode ─┼→ merge ─→ check ─→ output
  │            └→ segment 2 ─→ transcode ─┘    ↑
  └──────────────── original audio ────────────┘
```

The video is split once. The transcode, merge and check steps are then done for each
quality.

- **Splitting happens at keyframes**, so no re-encoding is needed at that step.
- **Audio is copied whole from the original**, which avoids gaps where segments join.
- **The result is checked.** FFmpeg can lose frames at a cut without reporting an
  error, so the engine compares frame counts and fails if they differ.
- **The output only appears once everything has succeeded**, so a failed run never
  leaves a broken file behind.

The engine starts FFmpeg through its own subprocess runner, built on `posix_spawn`,
pipes and `poll`. The reasons behind these choices are in
[docs/design.md](docs/design.md).

## Build

You need a C++20 compiler, Git, CMake 3.20 or newer, FFmpeg with FFprobe, and gRPC
with Protocol Buffers. On
macOS with Homebrew:

```bash
brew install cmake ffmpeg grpc
```

Then:

```bash
git clone https://github.com/agaa483/Distributed-Video-Transcoding-Engine.git
cd Distributed-Video-Transcoding-Engine
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

So far this has only been tested on macOS (Apple silicon).

## Use

Make several qualities, written to `videos/1080p.mp4`, `videos/720p.mp4` and so on:

```bash
./build/transcoder input.mp4 videos --qualities 1080,720,480,360
```

Qualities larger than the original are skipped. To make one file at the original
size instead:

```bash
./build/transcoder input.mp4 output.mp4
```

| Option | Meaning | Default |
|---|---|---|
| `--qualities LIST` | Qualities to make; the output is then a folder | original size |
| `--segment-seconds N` | Approximate segment length | `10` |
| `--codec NAME` | FFmpeg video encoder, such as `libx265` | `libx264` |
| `--crf N` | Quality: lower is better, with larger files | `23` |
| `--preset NAME` | Encoder speed, such as `fast` or `slow` | `medium` |

It prints how long splitting, transcoding and merging took.

## Test

```bash
ctest --test-dir build --output-on-failure
```

The tests generate their own small videos. CMake downloads GoogleTest during the
first build.

## Project structure

```text
src/process/      runs external programs and captures their output
src/media/        probe, transcode, split and merge videos
src/pipeline/     runs the steps in order and checks the result
src/main.cpp      command-line program
src/coordinator/  task list and network service for Phase 2 (in progress)
src/worker/       program that transcodes segments for the coordinator
proto/            messages between the coordinator and the workers
tests/            one test file per component
docs/design.md    how each part works, with diagrams, decisions and known limits
```

## Roadmap

- [x] **Phase 1:** sequential transcoding on one machine
- [ ] **Phase 2:** a coordinator and independent workers, using gRPC, Protocol
      Buffers and Docker
- [ ] **Phase 3:** capacity-aware, adaptive scheduling, benchmarked against
      round-robin
- [ ] **Phase 4:** heartbeat-based failure detection, task reassignment, retry
      limits and duplicate-result prevention

## Known limits

- Videos that cannot be split without changing their frames are rejected with an
  error. This includes some H.265 videos and some that were trimmed without
  re-encoding.
- Segments are stored as MP4, so codecs that MP4 does not support, such as ProRes,
  do not work.
- Subtitles and additional video tracks are dropped.
