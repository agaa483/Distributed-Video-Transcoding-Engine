# Design Notes

How each part works, what was decided and why. Every component has the same sections:
what it's for, a chart, an example, the decisions, and what can go wrong.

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
**Code:** `src/process/process_runner`

### What it's for

FFmpeg and FFprobe are separate programs. `run_process` starts one, waits for it to
end, and returns what it printed and how it ended. Every other component uses it.

### Chart

```text
   our program                               child process (FFmpeg)
        │
 1. pipe() x 2      create the stdout and stderr pipes
        │
 2. posix_spawnp ──────────────────────────→ starts
        │                                       │
 3. poll() + read() ←──── stdout pipe ───── normal output
        │           ←──── stderr pipe ───── logs and errors
        │                                       │
 4. waitpid() ←────────── exit status ───── ends
        │
        ▼
  ProcessResult
```

A pipe is a buffer in the operating system with a limited size. When it is full, the
program writing to it stops until someone reads. That is why step 3 has to watch both
pipes at once:

```text
 Reading stdout first, then stderr (wrong):

   we wait for stdout to finish ──────→ FFmpeg cannot finish: it is stuck
              ▲                         writing to the full stderr pipe
              │                                      │
              └──────── nobody empties stderr ←──────┘        deadlock
```

### Example

```text
run_process({"sh", "-c", "echo hello; echo oops >&2; exit 3"})

  exit_code    3
  term_signal  (empty)
  stdout_text  "hello\n"
  stderr_text  "oops\n"
```

There are three ways it can end, and the caller can tell them apart:

```text
                    ┌─ could not start ──→ throws std::system_error
 run_process(args) ─┼─ exited ───────────→ exit_code is set
                    └─ killed by signal ─→ term_signal is set
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Run the FFmpeg program | Link FFmpeg's libraries | Simpler, and an FFmpeg crash cannot take down our process. Costs process startup time and some control. |
| Pass an argument list | `system()` or `popen()` | Those use a shell, so special characters in a filename could run as a command. |
| `posix_spawnp` | `fork` + `exec` | Safer in a multithreaded program, and reports startup errors directly. |
| `poll()` both pipes | Read stdout, then stderr | Avoids the deadlock shown above. |
| Give the child an empty stdin | Inherit ours | FFmpeg reads keyboard commands from stdin, so it could consume terminal input or wait for an answer. |
| Throw if the child cannot start; return a non-zero exit as data | Throw for both | A failed transcode is an expected result for the caller to handle. Phase 4 retries depend on this. |

### What can go wrong

- A child that never ends blocks the caller. There is no timeout or cancellation yet.
- All output is held in memory. Fine for logs, not for video data.
- Calling `run_process` from several threads at once is not safe yet. Another
  thread could start a child between `pipe()` and `fcntl()`; that child would
  inherit the pipe and could delay end of file. Fix this before running jobs
  concurrently in one process.

### Tests

Normal output, non-zero exit, missing program, empty arguments, death by signal,
arguments containing spaces and shell characters, output large enough to fill a pipe,
empty stdin, and leaked file descriptors. Each test has a 10-second timeout, so a
deadlock fails instead of hanging.

<!-- In my own words (component 1): -->

## Component 2: Media probe

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/media/media_probe`

### What it's for

Answers questions about a video before we work on it. `probe_media` returns its
length, codec and size. `count_visible_frames` counts its frames, which the pipeline
uses to check that none were lost.

### Chart

```text
 movie.mp4 ──→ ffprobe ──→ text ──→ parse ──→ MediaInfo
               (run by               split each
               run_process)          line at "="
```

### Example

FFprobe prints text, and we turn it into a struct:

```text
 codec_name=h264              MediaInfo
 width=1280                     video_codec       "h264"
 height=720            ──→      width             1280
 duration=30.000000             height            720
                                duration_seconds  30.0
```

To count frames, FFprobe prints one line of flags per frame. Frames marked `D`
(discard) are stored in the file but never shown, so they are skipped:

```text
 K__   keyframe            counted
 ___   normal frame        counted
 _D_   hidden frame        skipped
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Read FFprobe's `key=value` output | JSON | No JSON library needed for four values. |
| Count frames from FFprobe's packet flags | Decode and count every frame | Same counts on 11 test videos, and much faster because nothing is decoded. |

### What can go wrong

- A missing file, a file that is not a video, or one with only audio throws
  `MediaError`.
- A video that does not state its duration is rejected.

<!-- In my own words (component 2): -->

## Component 3: Transcoder

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/media/video_transcoder`, `src/media/ffmpeg_command`

### What it's for

Converts one video file: decodes it and compresses it again with the codec, quality
and size we ask for. This is the slow step, and the one Phase 2 workers will run.

### Chart

```text
                     FFmpeg
          ┌───────────────────────────┐
 input ──→│ decode → resize → encode  │──→ out.partial.mp4
          └───────────────────────────┘          │
                                         ┌───────┴────────┐
                                     succeeded          failed
                                         │                │
                                         ▼                ▼
                                 rename to out.mp4    delete it
```

Because of the rename, `out.mp4` is either complete or absent. It is never
half-written, even if FFmpeg crashes.

### Example

```text
transcode("in.mp4", "out.mp4", {.video_codec = "libx264", .crf = 23, .quality = 360})

  quality = length of the shorter side

  landscape  1280 x 720  ──→  640 x 360
  portrait   720 x 1280  ──→  360 x 640
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Write to `name.partial.ext`, then rename | Write directly to the output | A crash never leaves a broken file that looks finished. |
| A quality is the length of the shorter side | Always the height | Portrait videos get sensible sizes: 720p is 1280x720 or 720x1280. |
| Copy audio unchanged | Re-encode it | Faster and lossless. The audio codec cannot be changed. |

### What can go wrong

- If FFmpeg fails, for example because of an unknown codec, `transcode` throws
  `MediaError` with FFmpeg's message. An existing output file is left alone.
- Using the same file as input and output is refused.
- The quality must be an even number, because most encoders need even sizes.

<!-- In my own words (component 3): -->

## Component 4: Segmenter

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/media/segmenter`

### What it's for

Cuts a video into segments that can be transcoded independently. Without this step
there would be nothing to share between workers.

### Chart

A video can only be cut cleanly at a **keyframe** (K). A keyframe is a complete
picture. The frames after it mostly store what changed, so they need it to be
decoded:

```text
 K . . . . K . . . . K . . . . K . . . .
 └────┬────┘
      these frames need the K before them

 cut at a K:      | K . . . . K . . . . |     every frame can be decoded
 cut elsewhere:   | . . . K . . . . K . |     the first frames cannot
```

### Example

A 30-second video with a keyframe every 2 seconds, asking for 7-second segments. Each
cut waits for the first keyframe at or after 7, 14, 21 and 28 seconds:

```text
 asked for:         7      14      21      28
 cut at:             8     14       22     28

 0                   8     14       22     28  30
 ├─── segment 0 ─────┼─ 1 ─┼── 2 ───┼─ 3 ──┼ 4 ┤
         8 s           6 s     8 s     6 s   2 s
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Cut by copying, at keyframes | Re-encode while splitting | Fast and lossless. Segment lengths depend on where the keyframes are. |
| Segments contain video only | Put audio in every segment | Encoding audio in pieces can add gaps or clicks at the joins. Workers also read less data. |
| Accept keyframes up to 50 ms early | Exact comparison | FFmpeg could skip a keyframe exactly on the boundary, making the segment too long. |

### What can go wrong

- **Open-GOP video can lose frames.** In some videos, frames just after a keyframe
  also depend on frames before it, so cutting there makes them undecodable. In a
  20-second H.265 test, 5 of 600 frames were lost without any error, and the video
  after that cut played about 0.17 s early. The pipeline detects this and fails.

  ```text
   normal:    . . . | K . . .       after the cut, everything needed is there
   open GOP:  . . . | K b b .       b also needs a frame from before the cut
                  ▲     │ │
                  └─────┴─┘
  ```

- **Videos trimmed without re-encoding** keep the removed frames, marked hidden.
  Splitting makes them visible again. The pipeline detects this and fails too.
- Segments are MP4 files, so codecs MP4 cannot hold (such as ProRes) fail with an
  error.
- A video with few keyframes gives few segments, which limits parallelism in Phase 2.

<!-- In my own words (component 4): -->

## Component 5: Merger

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/media/merger`

### What it's for

Joins transcoded segments back into one video, in order, and adds the audio from the
original file.

### Chart

```text
 segment 0 ─┐
 segment 1 ─┼──→ joined video ─┐
 segment 2 ─┘                  ├──→ output.mp4
                               │
 original  ──→ audio only ─────┘
```

Nothing is encoded again. The compressed data is copied, so this step is fast and
loses no quality.

### Example

FFmpeg reads the order from a small text file that we write and then delete:

```text
 output.mp4.segments.txt

   file '/videos/work/segment_000000.mp4'
   file '/videos/work/segment_000001.mp4'
   file '/videos/work/segment_000002.mp4'
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Join by copying | Re-encode while merging | Fast and lossless, but every segment must use the same encoder settings. |
| Take the audio from the original | Join audio from the segments | The audio was never cut, so there are no gaps or clicks. |
| Throw if a segment is missing | Skip it | A gap must never go unnoticed. |

### What can go wrong

- Subtitles and extra video tracks are dropped.
- If audio and video start at different times in the original, that offset is lost.

### Checked by hand

Components 4, 3 and 5 in a row kept every frame, with matching timestamps, for a
5-minute 29.97 fps video (150 segments), a variable frame rate video, and MPEG-TS and
MKV inputs. A VP9 WebM also worked, but had only one segment. All were generated test
videos, not real recordings.

<!-- In my own words (component 5): -->

## Component 6: Pipeline and CLI

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/pipeline/pipeline`, `src/main.cpp`

### What it's for

Runs components 2-5 in the right order, for every quality, and checks the result.
`main.cpp` only reads the command line, calls `run_pipeline` and prints the result.

One run can produce several versions of a video, such as 1080p, 720p, 480p and 360p,
as streaming services do.

### Chart

```text
 probe        is this a usable video?
   │
 split        once
   │
 transcode    for each quality:
   │              for each segment:
   │                  transcode(segment, quality)
   │
 merge        once per quality
   │
 check        same number of frames as the original?
   │
   ├─ yes ──→ move all files into place
   │
   └─ no ───→ error, and no output is written
```

Everything happens in a temporary folder, which is deleted at the end, even if a step
fails:

```text
 videos/
 ├── transcoder-XXXXXX/         temporary
 │   ├── source/                segments from the split
 │   ├── output_0/              the same segments at 720p
 │   ├── output_1/              the same segments at 360p
 │   ├── merged_0.mp4  ──┐
 │   └── merged_1.mp4  ──┼─┐
 ├── 720p.mp4  ←─────────┘ │    moved here only after every check passes
 └── 360p.mp4  ←───────────┘
```

### Example

```text
$ ./build/transcoder movie.mp4 videos --qualities 1080,720,360

Skipping 1080p: the original is only 720p
Transcoded 1/6                              3 segments x 2 qualities
...
Transcoded 6/6
Wrote videos/720p.mp4
Wrote videos/360p.mp4
900 frames, 3 segments
Split:     0.0241139 s
Transcode: 2.68424 s
Merge:     0.0740292 s
```

This was one run on a generated 30-second video, not a benchmark. Almost all of the
time is spent transcoding, which is the part Phase 2 shares between workers.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Fail if the number of visible frames changes | Trust FFmpeg's exit code | FFmpeg reports success even when splitting lost frames. |
| Merge in the temporary folder, check, then rename | Merge directly to the output | A bad result never replaces a good file. |
| Temporary folder next to the output | The system's temporary folder | A rename only works within one disk, and segments can be large. |
| Publish all files together, after all checks pass | Publish each when ready | A failed run does not leave an incomplete set. |
| Skip qualities larger than the original | Enlarge the video | Enlarging makes the file bigger without adding detail. |
| Measure each step separately | Measure only the total | Later phases speed up transcoding only, so its share limits the possible speedup. |

### What can go wrong

- Rejected videos (open GOP, hidden frames) cannot be processed at all. A possible
  fix is to transcode them in one piece instead.
- Every quality uses the same encoder, CRF and preset.
- Very wide videos can miss a quality: 1920x800 counts as 800p, so 1080p is skipped.
- Pressing Ctrl-C leaves the `transcoder-XXXXXX` folder behind, because the signal
  ends the program without running destructors. The output is not affected.
- The check compares the number of frames, not what they look like.

<!-- In my own words (component 6): -->

# Phase 2: Distributed processing

**Status:** In progress. Components 7-9 are implemented; 10 and 11 are planned.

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
| Round-robin: task `i` belongs to worker `i mod N` | First free worker takes the next task | This is the baseline for Phase 3. The coordinator must be told the number of workers in advance. |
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

## Component 7: Task manager

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/coordinator/task_manager`

### What it's for

The list of transcodes that need doing, kept in the coordinator's memory. It decides
which task a worker gets, records what happened to it, and knows when the job is over.
It contains no networking: component 8 connects it to the workers.

### Chart

```text
 worker threads in the coordinator                     main thread

 request_task(worker) ───┐                         wait_until_finished()
 report_success(...)  ───┼──→ ┌─────────┐                   │
 report_failure(...)  ───┘    │  MUTEX  │                sleeping
                              ├─────────┤                   │
                              │  tasks  │ ── "finished" ──→ wakes up
                              └─────────┘
```

Each task moves through these states:

```text
            request_task          report_success
 [waiting] ─────────────→ [running] ──────────→ [done]
                              │
                              └───────────────→ [failed]
                                report_failure
```

Round-robin means task `i` belongs to worker `i % worker_count`:

```text
 task      0    1    2    3    4    5
 worker    0    1    0    1    0    1        with 2 workers
```

The mutex is a lock that one thread can hold at a time. Every function takes it first,
because reading and then changing the table has to happen as one step. Without it, two
requests for the same worker can overlap:

```text
 thread 1                          thread 2
 reads: task 2 is waiting
                                   reads: task 2 is waiting
 sets task 2 to running
                                   sets task 2 to running   ← handed out twice
```

Different workers never compete for the same task, because round-robin gives each its
own. They still share the counters that decide when the job is finished, so they need
the lock as well.

### Example

3 segments at 2 qualities, with 2 workers:

```text
request_task(0)      -> task 0: c0 at 720p
request_task(1)      -> task 1: c1 at 720p
report_success(0, 0)
request_task(0)      -> task 2: c2 at 720p
report_success(1, 1)
request_task(1)      -> task 3: c0 at 360p
report_success(0, 2)
request_task(0)      -> task 4: c1 at 360p
report_success(1, 3)
request_task(1)      -> task 5: c2 at 360p
report_success(0, 4)
request_task(0)      -> nothing
report_success(1, 5)
wait_until_finished() -> no error
```

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Find a worker's next task by stepping through the table | One queue per worker | No second data structure to keep in step. Looking through a few hundred rows is instant compared with a transcode. |
| One mutex around everything | One lock per task | Every operation is short, and some need to see the whole table. |
| Sleep on a condition variable until finished | Check in a loop | A loop wastes CPU, or reacts late if it sleeps between checks. |
| After a failure, hand out no new tasks but let running ones end | Stop at once | Workers may still be writing files that the coordinator would delete. |
| Reject a report from the wrong worker, or for a task that is not running | Ignore it | It means there is a bug, so it should be noticed. Phase 4 has to revisit this, because late reports become normal once tasks are reassigned. |

### What can go wrong

- A worker that never reports leaves its task in `running`, so `wait_until_finished`
  never returns. Phase 4 adds recovery.
- A worker gets nothing once its own tasks are taken, even if another worker still has
  many waiting. Phase 3 addresses this.
- It does not check that a worker asks for only one task at a time. The worker program
  does that.

### Tests

Round-robin order, finishing, waiting for the last task, failures, invalid reports, and
8 threads competing for 10,000 tasks. With the lock removed from `request_task`, that
last test failed 10 out of 10 times. ThreadSanitizer, which detects unsafe sharing
between threads, finds no problems in the real version.

<!-- In my own words (component 7): -->

## Component 8: Messages and coordinator service

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `proto/coordinator.proto`, `src/coordinator/coordinator_service`

### What it's for

Lets workers use the task manager over the network. The task manager only works inside
the coordinator's process, and workers are separate programs, possibly on other
machines. This component defines the messages they exchange and answers them.

### Chart

gRPC lets one program call a function in another. Protocol Buffers defines what is
sent and turns it into bytes:

```text
 WORKER PROCESS                                COORDINATOR PROCESS

 calls RequestTask(worker_id = 0)
        │
        ▼
 ┌─────────────┐                               ┌─────────────────────┐
 │ client stub │ ──── request as bytes ──────→ │ gRPC server         │
 │ (generated) │                               │ picks a thread      │
 │             │                               └──────────┬──────────┘
 │             │                                          ▼
 │             │                               ┌─────────────────────┐
 │             │                               │ coordinator service │ ← component 8
 │             │                               └──────────┬──────────┘
 │             │                                          ▼
 │             │                               ┌─────────────────────┐
 │             │                               │ task manager        │ ← component 7
 │             │                               └──────────┬──────────┘
 │             │ ←──── reply as bytes ────────────────────┘
 └──────┬──────┘
        ▼
 gets "c0 at 720p"
```

The messages are described once, in a `.proto` file. A tool called `protoc` generates
the C++ code for both sides from it, so they always agree on the format:

```text
                        ┌──→ C++ message classes   (both programs)
 coordinator.proto ─────┼──→ client stub           (worker)
              protoc    └──→ server base class     (coordinator)
```

### The three calls

```text
 worker                                     coordinator

 Register()            ───────────────────→ next free worker ID
                       ←── worker_id = 0 ──

 RequestTask(0)        ───────────────────→ have all workers registered?
                       ←── wait ───────────    no:  try again shortly
                       ←── task ───────────    yes: a task for worker 0
                       ←── finished ───────    yes, but nothing is left: exit

 ReportResult(0, ...)  ───────────────────→ report_success or report_failure
                       ←── ok ─────────────
```

What a task message contains:

| Field | Example | Used for |
|---|---|---|
| `task_id` | `3` | Reporting the result |
| `input_file` | `source/segment_000000.mp4` | What to read, relative to the shared folder |
| `output_file` | `360p/segment_000000.mp4` | Where to write the result |
| `quality` | `360`, or not set | Resizing |
| `codec`, `crf`, `preset` | `libx264`, `23`, `medium` | Encoder settings |

File names are relative because the shared folder can be at a different path for each
program, for example inside a container.

### Example

Two workers and two tasks. This is real output, with the coordinator's side and the
workers' side running as two separate programs:

```text
 worker A   Register             -> worker_id 0
 worker A   RequestTask(0)       -> wait                   B has not registered yet
 worker B   Register             -> worker_id 1
 worker A   RequestTask(0)       -> task 0: source/segment_000000.mp4
                                         to 360p/segment_000000.mp4
 worker B   RequestTask(1)       -> task 1: source/segment_000001.mp4
                                         to 360p/segment_000001.mp4
 worker A   ReportResult(0, 0)   -> ok
 worker A   RequestTask(0)       -> finished
 worker B   ReportResult(1, 0)   -> error: worker 1 is not running task 0
 worker B   ReportResult(1, 1)   -> ok
 worker B   RequestTask(1)       -> finished
```

`ReportResult(1, 0)` was wrong on purpose. The worker got a clear error, and the
coordinator carried on.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| gRPC with Protocol Buffers | JSON over HTTP, or raw sockets | The message format is checked at compile time, and the networking code is generated. Costs a large dependency. |
| Synchronous server: each call runs on its own thread | Asynchronous server | Much simpler, and fast enough for a few workers making short calls. The task manager is already thread-safe. |
| Answer "wait" and let the worker ask again | Keep the call open until there is work | Simpler for both sides. Costs a short delay at the start. |
| Hand out no tasks until every expected worker has registered | Start with the first worker | All workers start together, so benchmarks are fair, and a missing worker is noticed immediately. |
| Send the encoder settings with every task | Configure each worker | Segments can only be joined if all of them used the same settings. |
| The service only translates between messages and the task manager | Put scheduling in the service | Scheduling can be tested without a network, and Phase 3 can change it without touching the messages. |

### What can go wrong

- If fewer workers start than expected, the others wait forever.
- If more workers start than expected, the extra ones are refused with an error.
- An invalid request, such as an unknown worker ID, gets a reply that says what was
  wrong. Without that, gRPC would catch the exception and reply "unknown error".
- If the reply to `RequestTask` is lost, the task stays in `running` although no worker
  has it. Phase 4 adds recovery.
- Nothing is encrypted or authenticated, so anyone who can reach the port can take
  tasks or report false results. It must stay on a private network.

### Tests

Every test starts a real server on this computer and calls it over the network:
registering, waiting, task contents, refusing extra workers, invalid requests,
failures, and 4 workers at once sharing 100 tasks.

### In my own words

Component 8 lets the worker communicate with the list of tasks. The worker asks for a
task and reports when it's done, and component 8 reads or updates the list for it.

## Component 9: Worker program

**Status:** Implemented. Tested on macOS, not yet on Linux.
**Code:** `src/worker/`

### What it's for

The program that does the video work in Phase 2. It asks the coordinator for a task,
converts that segment with `transcode`, reports the result, and repeats until nothing
is left. You start as many workers as you want.

### Chart

The worker connects two parts that already exist:

```text
 WORKER PROCESS                                     COORDINATOR PROCESS

 ┌───────────────────────┐                          ┌─────────────────┐
 │ worker loop           │ ←──── messages ────────→ │ service         │
 │   │                   │      (component 8)       │ task manager    │
 │   ▼                   │                          └─────────────────┘
 │ transcode()           │
 │ (component 3)         │
 │   │                   │
 │   ▼                   │
 │ FFmpeg                │
 └───┼───────────────┬───┘
     │ reads         │ writes
     ▼               ▼
 ┌─────────────────── SHARED FOLDER ───────────────────┐
 │ source/segment_000000.mp4   360p/segment_000000.mp4 │
 └─────────────────────────────────────────────────────┘
```

The loop:

```text
 start
   │
   ▼
 Register ── coordinator not ready? wait up to 30 seconds for it
   │
   ▼
 RequestTask ←───────────────────────────────┐
   │                                         │
   ├── finished ──→ exit                     │
   │                                         │
   ├── wait ──────→ sleep 0.2 seconds ───────┤
   │                                         │
   └── task                                  │
         │                                   │
         ▼                                   │
     transcode(input, output)                │
         │                                   │
         ├── worked ──→ ReportResult(ok) ────┤
         │                                   │
         └── failed ──→ ReportResult(error) ─┘
```

### Example

How one task message becomes a transcode, for a worker started with
`--shared-dir /videos/work`:

```text
 task message                                 what the worker runs

 input_file   source/segment_000000.mp4       transcode(
 output_file  360p/segment_000000.mp4    ──→    "/videos/work/source/segment_000000.mp4",
 quality      360                               "/videos/work/360p/segment_000000.mp4",
 codec        libx264                           {libx264, crf 23, medium, 360})
 crf          23
 preset       medium
```

Starting two workers, each in its own terminal:

```text
 ./build/worker --coordinator localhost:50051 --shared-dir /videos/work
 ./build/worker --coordinator localhost:50051 --shared-dir /videos/work
```

Real output for a 30-second video (3 segments) at 720p and 360p:

```text
 Registered as worker 0                   Registered as worker 1
 Task 0: 720p/segment_000000.mp4 done     Task 1: 720p/segment_000001.mp4 done
 Task 2: 720p/segment_000002.mp4 done     Task 3: 360p/segment_000000.mp4 done
 Task 4: 360p/segment_000001.mp4 done     Task 5: 360p/segment_000002.mp4 done
 Nothing left to do                       Nothing left to do
```

After merging, both qualities had all 900 frames of the original. The coordinator was a
small test program, because component 10 does not exist yet.

### Decisions

| Decision | Alternative | Reason |
|---|---|---|
| Reuse `transcode` unchanged | Write a version for workers | The same code runs in Phase 1 and Phase 2, so comparing their speed is fair. |
| One task at a time; start more workers to do more | Several tasks at once in one worker | FFmpeg already uses several cores, and `run_process` is not safe to call from several threads. |
| A failed transcode is reported, and the worker keeps running | Exit on failure | The video is the problem, not the worker. The coordinator decides what happens next. |
| Wait up to 30 seconds for the coordinator at the start | Exit at once | Workers can be started first, and with Docker everything starts at about the same time. |
| Exit if the connection is lost later | Try again | Repeating a lost `RequestTask` could leave a task marked as running that no worker has. Safe retries need Phase 4. |
| Check the shared folder before registering | Let the transcodes fail | One clear message, instead of an FFmpeg error for every task. |
| Send error messages as raw bytes, shortened to 4,000 characters | Send them as text | Protocol Buffers rejects text that is not valid UTF-8, and FFmpeg's output might not be. The report itself would be lost. |
| Keep the loop separate from `main` | Everything in `main.cpp` | The loop can be tested without starting a program. |

### What can go wrong

- If a worker crashes or loses its connection, its task stays in `running` and the job
  never finishes. Phase 4 adds recovery. Confirmed by killing one of two workers
  during a task:

  ```text
   worker 0   task 0 running ──→ killed
   worker 1   tasks 1, 3, 5 done ──→ "nothing left to do"
   coordinator                  ──→ waits forever for tasks 0, 2 and 4
  ```

- If the shared folder exists but is the wrong one, the first transcode fails. The
  error is reported, and the job stops.
- If FFmpeg hangs, the worker hangs with it, because `run_process` has no timeout.
- A worker on a slow computer holds up its own tasks. Phase 3 addresses this.

### Tests

Real segments converted over the network, a broken segment, a coordinator that starts
late, never starts, or disappears, a missing shared folder, wrong usage, and two worker
programs running at the same time.

<!-- In my own words (component 9): -->
