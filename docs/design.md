# Design Notes

Records what was decided and why. Each component is marked **Proposed** or
**Implemented**.

## Architecture

### Phase 1 data flow

One program does everything. This example is a 30-second video cut into 3 segments
(c0, c1, c2) at 2 qualities, which makes 3 x 2 = 6 transcodes:

```text
              movie.mp4
                  │
                  ▼
           ┌─────────────┐
           │    SPLIT    │
           └──────┬──────┘
                  ▼
            c0   c1   c2
                  │
                  ▼
           ┌─────────────┐
           │  TRANSCODE  │   one at a time
           │             │
           │ 1. c0 720p  │
           │ 2. c1 720p  │
           │ 3. c2 720p  │
           │ 4. c0 360p  │
           │ 5. c1 360p  │
           │ 6. c2 360p  │
           └──────┬──────┘
                  ▼
           ┌─────────────┐
           │    MERGE    │   once per quality, then check the frame count
           └──┬───────┬──┘
              ▼       ▼
        720p.mp4     360p.mp4
```

### Why split the video in Phase 1?

Transcoding the whole file in one FFmpeg call would be simpler. Splitting it now
makes a segment the unit of work that Phase 2 will distribute, and gives a
sequential baseline that runs the same steps as the distributed version.

### Module dependencies

```text
main.cpp -> pipeline -> media -> process
```

Dependencies only go in this direction, so a Phase 2 worker can use `media`
without including the pipeline.

### Repository layout

- Folders are added when a phase needs them.
- Everything except `main.cpp` is built as a library shared by the CLI, the tests
  and later the workers.
- Headers sit next to their source files. A separate `include/` folder mainly
  helps libraries published for others.

## Component 1: Subprocess runner

**Status:** Implemented. Tested on macOS, not yet on Linux.

### Problem

FFmpeg and FFprobe are separate programs. We need to start them, pass arguments
safely, capture their output, and distinguish three outcomes: could not start,
exited with a status code, or was killed by a signal. Phase 4 retry logic will
depend on that distinction.

### Interface

```cpp
ProcessResult run_process(const std::vector<std::string>& args);
```

### Steps

1. Create one pipe for stdout and one for stderr.
2. Start the child with `posix_spawnp`, with stdin connected to `/dev/null`.
3. Read both pipes using `poll()` until both close.
4. Call `waitpid()` to collect the exit status and clean up the child.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Run the FFmpeg program | Link FFmpeg's libraries | Simpler, and an FFmpeg crash cannot take down our process. Costs process startup time and some control. |
| Pass an argument list | `system()` or `popen()` | Those use a shell, so special characters in a filename could run as a command. |
| `posix_spawnp` | `fork` + `exec` | Safer in a multithreaded program, and reports startup errors directly. |
| `poll()` both pipes | Read stdout, then stderr | Reading one at a time can deadlock if the child fills the other pipe. |
| Give the child an empty stdin | Inherit ours | FFmpeg reads keyboard commands from stdin, so it could consume terminal input or wait for an answer. |
| Throw if the child cannot start; return a non-zero exit as data | Throw for both | A failed transcode is an expected result for the caller to handle. |

### Tests

Using GoogleTest, downloaded by CMake: normal output, non-zero exit, missing
program, empty arguments, death by signal, arguments containing spaces and shell
characters, output large enough to fill a pipe, empty stdin, and leaked file
descriptors. Each test has a 10-second timeout, so a deadlock fails instead of
hanging.

### Known limits

- No timeout or cancellation: a child that never ends blocks the caller. To be
  added when a later component needs it.
- All output is held in memory. Fine for logs, not for video data.
- Calling `run_process` from several threads at once is not safe yet. Another
  thread could start a child between `pipe()` and `fcntl()`; that child would
  inherit the pipe and could delay end of file. Fix this before running jobs
  concurrently in one process.

## Components 2-5: Media operations

**Status:** Implemented. Tested on macOS, not yet on Linux.

| Component | Function | Job |
|---|---|---|
| 2. Probe | `probe_media` | Read duration, codec and size with FFprobe |
| 3. Transcoder | `transcode` | Re-encode one video |
| 4. Segmenter | `split_video` | Cut a video into chunks at keyframes |
| 5. Merger | `merge_segments` | Join chunks and add the original audio |

`ffmpeg_command` holds what they share: running FFmpeg, turning failures into a
`MediaError`, and writing output safely.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Read FFprobe's `key=value` output | JSON | No JSON library needed for four values. |
| Write to `name.partial.ext`, then rename | Write directly to the output | A crash never leaves a broken file that looks finished. |
| Cut by copying, at keyframes | Re-encode while splitting | Fast and lossless. Chunk lengths depend on where the keyframes are. |
| Chunks contain video only; the merger copies audio from the original | Put audio in every chunk | Encoding audio in pieces can add gaps or clicks at the joins. Workers also receive less data. The audio codec cannot be changed. |
| Join by copying | Re-encode while merging | Fast and lossless, but every chunk must use the same encoder settings. |
| Throw if a chunk is missing | Skip it | A gap must never go unnoticed. |

### Known limits

- **Open-GOP video can lose frames.** In some videos, frames just after a keyframe
  also depend on frames before it. Cutting there makes them undecodable. In a
  20-second H.265 test, 5 of 600 frames were lost without any error, and the
  video after that cut played about 0.17 s early. The pipeline
  detects this and fails.
- **Videos trimmed without re-encoding** keep the removed frames, marked hidden.
  Splitting makes them visible again. The pipeline detects this and fails too.
- Chunks are MP4 files, so codecs MP4 cannot hold (such as ProRes) fail with an error.
- A video with few keyframes gives few chunks, which limits parallelism in Phase 2.
- Subtitles and extra video tracks are dropped.
- If audio and video start at different times in the original, that offset is lost.

### Checked by hand

Split, transcode and merge kept every frame, with matching timestamps, for a
5-minute 29.97 fps video (150 chunks), a variable frame rate video, and MPEG-TS
and MKV inputs. A VP9 WebM also worked, but had only one chunk. All were
generated test videos, not real recordings.

## Component 6: Pipeline and CLI

**Status:** Implemented. Tested on macOS, not yet on Linux.

`run_pipeline` connects components 2-5: probe, split, transcode each chunk in
order, merge, check, publish. `main.cpp` only reads the command line, calls it and
prints the result.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Fail if the number of visible frames changes | Trust FFmpeg's exit code | FFmpeg reports success even when splitting lost frames. |
| Count frames from FFprobe's packet flags, skipping hidden ones | Decode and count every frame | Same counts on 11 test videos, and much faster because nothing is decoded. |
| Merge in the temporary folder, check, then rename | Merge directly to the output | A bad result never replaces a good file. |
| Temporary folder next to the output | The system's temporary folder | A rename only works within one disk, and chunks can be large. |
| Measure each step separately | Measure only the total | Later phases speed up transcoding only, so its share limits the possible speedup. |

### Multiple qualities

One run can produce several versions of a video, such as 1080p, 720p, 480p and
360p, as streaming services do. The video is split once, every segment is
transcoded at every quality, and each quality is merged separately.

| Decision | Alternative | Reason |
|---|---|---|
| A quality is the length of the shorter side | Always the height | Portrait videos get sensible sizes: 720p is 1280x720 or 720x1280. |
| Skip qualities larger than the original | Enlarge the video | Enlarging makes the file bigger without adding detail. |
| Publish all files together, after all checks pass | Publish each when ready | A failed run never leaves an incomplete set. |

### Known limits

- Every quality uses the same encoder, CRF and preset.
- Very wide videos can miss a quality: 1920x800 counts as 800p, so 1080p is skipped.
- Rejected videos (open GOP, hidden frames) cannot be processed at all. A possible
  fix is to transcode them in one piece instead.
- Pressing Ctrl-C leaves the `transcoder-XXXXXX` folder behind, because the signal
  ends the program without running destructors. The output is not affected.
- The check compares the number of frames, not what they look like.

# Phase 2: Distributed processing

**Status:** Designed, not implemented.

## Overview

Only the middle step of the pipeline changes. Splitting, merging and checking stay
the same.

The same example as in Phase 1, with 2 workers:

```text
              movie.mp4
                  │
                  ▼
           ┌─────────────┐
           │    SPLIT    │  coordinator
           └──────┬──────┘
                  ▼
           ┌─────────────┐
           │  TASK LIST  │  coordinator
           └──┬───────┬──┘
              │       │
              ▼       ▼
       ┌──────────┐ ┌──────────┐
       │ WORKER A │ │ WORKER B │   at the same time
       │          │ │          │
       │ c0 720p  │ │ c1 720p  │
       │ c2 720p  │ │ c0 360p  │
       │ c1 360p  │ │ c2 360p  │
       └──────┬───┘ └───┬──────┘
              │         │
              ▼         ▼
           ┌─────────────┐
           │    MERGE    │  coordinator, then check the frame count
           └──┬───────┬──┘
              ▼       ▼
        720p.mp4     360p.mp4
```

The 6 transcodes are the same, but two workers share them. In the ideal case, where
each worker has its own CPU cores:

```text
Phase 1:   [c0 720][c1 720][c2 720][c0 360][c1 360][c2 360]

Phase 2 A: [c0 720][c2 720][c1 360]
        B: [c1 720][c0 360][c2 360]
```

The task list is how the coordinator knows who is doing what. Partway through, it
looks like this:

```text
 task      worker   state
─────────────────────────────
 c0 720p     A      done
 c1 720p     B      done
 c2 720p     A      running
 c0 360p     B      running
 c1 360p     A      waiting
 c2 360p     B      waiting
```

When every task is done, the coordinator merges. The two roles are:

- **Coordinator:** splits the video, keeps the task list, hands tasks out, then
  merges and checks each quality.
- **Worker:** repeatedly asks for a task, runs `transcode` on it, and reports the
  result.

```text
worker                          coordinator
  |-- Register ------------------->  returns a worker ID
  |-- RequestTask ---------------->  a task, "wait", or "all done"
  |      (runs FFmpeg)
  |-- ReportResult --------------->  success, or an error message
```

A task is **one segment at one quality**: 60 segments at 4 qualities make 240 tasks.
A task moves through these states:

```text
waiting -> running -> done
                   -> failed
```

## Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Workers ask for work (pull) | Coordinator sends work (push) | The coordinator does not have to connect to workers, and a busy worker simply does not ask. |
| Segments are in a folder shared by all programs; messages carry file names | Send video data over gRPC | Much simpler. Every worker must be able to reach the folder. File transfer could be added later without changing the task manager. |
| Round-robin: task `i` belongs to worker `i mod N` | First free worker takes the next task | This is the baseline for Phase 3. The coordinator must know the number of workers, so it waits for all of them to register first. |
| Order tasks by quality: all segments at 1080p, then all at 720p, and so on | Order by segment: segment 0 at every quality, then segment 1 | With 4 qualities and 4 workers, ordering by segment would give one worker every 1080p task and another every 360p task. That would make round-robin look worse than it is, and the Phase 3 comparison unfair. |
| One task at a time per worker | Several at once | FFmpeg already uses several cores, and `run_process` is not yet safe to call from several threads. |
| One video per run | A server that is always on | Less to build, and enough for benchmarking. |
| Protect the task list with one mutex | Lock-free structures | Requests are short and rare compared with transcoding, so contention does not matter. |

## Components

| # | Component | Location |
|---|---|---|
| 7 | Task manager: task states, round-robin, thread safety. No networking. | `src/coordinator/` |
| 8 | Messages and coordinator service | `proto/`, `src/coordinator/` |
| 9 | Worker program | `src/worker/` |
| 10 | Coordinator program: split, serve, merge, check. Shares its steps with `run_pipeline`. | `src/coordinator/`, `src/pipeline/` |
| 11 | Docker images, and running several workers together. First test on Linux. | `docker/` |

## Known limits

- If a worker crashes or disconnects, its task stays in `running` and the job never
  finishes. Phase 4 adds recovery.
- Tasks differ a lot in length. In one measurement, a 10-second segment took 1.30 s
  at 1080p and 0.32 s at 360p. Round-robin ignores this.
- If a task fails, the whole job fails. Phase 4 adds retries.
- With round-robin, one slow worker delays the whole job. Phase 3 addresses this.
- Workers on the same machine compete for its cores. For fair benchmarks, each
  container gets a fixed number of cores.
- Connections are not encrypted or authenticated, so they must stay on a private
  network.
